"""Host tests — renewable MoveAxis authorization (ASTRO01.7.3, D24/D30).

The production motors layer authorizes each axis's manual correction with an originating
transaction id and a 250 ms half-open monotonic deadline; the coordinator removes an expired
manual component, and a valid renewal extends the deadline without touching the velocity,
MRES or chopper.  These tests exercise the production entry points directly; MOUNT v2 manual
movement is unchanged and not wired to the renewable authorization.
"""
import time
import unittest

from harness import Harness

# MotorResultCode.
MOTOR_OK = 0
MOTOR_ERR_INVALID_AXIS = 1
MOTOR_ERR_OUT_OF_RANGE = 2
MOTOR_ERR_NOT_READY = 3
MOTOR_ERR_HARDWARE_ERROR = 4
MOTOR_ERR_PARKED = 5
MOTOR_ERR_BUSY = 6
MOTOR_ERR_INVALID_AUTHORIZATION = 7

STATUS_READY = 0
STATUS_SLEWING = 1
STATUS_TRACKING = 2
STATUS_PARKED = 3
STATUS_ERROR = 4

TERM_LIMIT = 3

AUTH_MS = 250


class MoveAxisAuthorizationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    # ── helpers ─────────────────────────────────────────────────────────────

    def _authorize(self, axis, velocity, auth_id):
        return self.h.lib.host_move_axis_authorize(axis, velocity, auth_id)

    def _renew(self, axis, auth_id):
        return self.h.lib.host_move_axis_renew(axis, auth_id)

    def _auth_id(self, axis):
        return self.h.lib.host_move_axis_auth_id(axis)

    def _auth_deadline(self, axis):
        return self.h.lib.host_move_axis_auth_deadline(axis)

    def _now(self):
        return self.h.lib.host_time_now_us()

    def _steps_per_deg(self):
        return (self.h.canonical_microsteps() * self.h.lib.host_gear_ratio()
                / self.h.lib.host_full_step_deg())

    def _capacity(self):
        mres = self.h.lib.host_microsteps_active()
        self.assertGreater(mres, 0)
        steps_per_dps = self.h.lib.host_gear_ratio() / self.h.lib.host_full_step_deg()
        return self.h.pulse_budget_hz() / (steps_per_dps * mres)

    def _rejecting_velocity(self):
        return self._capacity() * 2.0

    def _wait_move(self, axis):
        getter = self.h.lib.host_ra_steps if axis == 0 else self.h.lib.host_dec_steps
        start = getter()
        self.h.wait_until(lambda: getter() != start, 1.0, f"axis {axis} moves")

    def _wait_time(self, target_us, timeout=5.0):
        """Bounded wait for the virtual clock to reach `target_us`; fails if it stalls
        instead of blocking indefinitely (E465)."""
        deadline = time.monotonic() + timeout
        while self._now() < target_us:
            if time.monotonic() > deadline:
                raise AssertionError(f"virtual clock stalled before {target_us}")
            time.sleep(0.001)

    # ── initial authorization and renewal ───────────────────────────────────

    def test_initial_authorization(self):
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        self.assertEqual(self._auth_id(0), 42)
        self.assertGreater(self._auth_deadline(0), self._now())
        self._wait_move(0)

    # ── state admission (D28): REST/TRACKING admit; SLEWING/PARKED/ERROR reject ──

    def test_authorize_from_parked_rejected(self):
        # PARKED blocks manual movement (D28): rejected with PARKED, no session or motion.
        h = self.h
        self.assertEqual(h.lib.host_motors_park(), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_ERR_PARKED)
        self.assertEqual(h.lib.host_status(), STATUS_PARKED, "PARKED preserved")
        self.assertEqual(self._auth_id(0), 0, "no authorization established")

    def test_authorize_from_error_rejected(self):
        # A latched ERROR rejects manual movement with HARDWARE_ERROR, preserving the fault.
        h = self.h
        self.assertEqual(h.lib.host_enter_hardware_fault(), 1)
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_ERR_HARDWARE_ERROR)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR, "ERROR preserved")
        self.assertEqual(self._auth_id(0), 0, "no authorization established")

    def test_zero_id_nonzero_velocity_rejected_from_rest(self):
        # E466: a nonzero velocity with id 0 is rejected before any movement, session,
        # configuration or authorization side effect.
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 0), MOTOR_ERR_INVALID_AUTHORIZATION)
        self.assertEqual(h.lib.host_status(), STATUS_READY, "no session established")
        self.assertEqual(self._auth_id(0), 0)
        self.assertEqual(h.lib.host_ra_steps(), 0, "no movement")

    def test_zero_id_nonzero_velocity_rejected_during_session(self):
        # E466: the same rejection during an existing authorized session preserves the
        # previous velocity, authorization id and deadline.
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        deadline0 = self._auth_deadline(0)
        self.assertEqual(self._authorize(0, 0.5, 0), MOTOR_ERR_INVALID_AUTHORIZATION)
        self.assertEqual(self._auth_id(0), 42, "auth id preserved")
        self.assertEqual(self._auth_deadline(0), deadline0, "deadline preserved")
        self._wait_move(0)  # the previously admitted velocity still moves the axis

    def test_valid_renewal_extends_deadline(self):
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        deadline0 = self._auth_deadline(0)
        mres = h.lib.host_microsteps_active()
        chop = h.lib.host_chop_mode()

        # E470: the production deadline is `now + 250 ms`, so equal deadlines are legitimate
        # if the deterministic monotonic clock has not advanced between admission and
        # renewal.  Advance normal simulated time before renewing, staying well within the
        # 250 ms lifetime, so the renewal's new deadline is strictly greater.
        self._wait_time(self._now() + 100000)   # ~100 ms virtual
        self.assertLess(self._now(), deadline0, "still before the original deadline")

        before = self._now()
        self.assertEqual(self._renew(0, 42), MOTOR_OK)
        after = self._now()
        new_deadline = self._auth_deadline(0)

        self.assertGreater(new_deadline, deadline0, "renewal extends the deadline")
        # The new deadline is `renewal_time + 250 ms`, where the renewal reads the monotonic
        # clock between `before` and `after` (under the control mutex), so the deadline must
        # lie within [before, after] + 250 ms (no arbitrary tolerance, E470).
        self.assertGreaterEqual(new_deadline, before + AUTH_MS * 1000)
        self.assertLessEqual(new_deadline, after + AUTH_MS * 1000)
        self.assertEqual(self._auth_id(0), 42, "auth id unchanged")
        self.assertEqual(h.lib.host_microsteps_active(), mres, "MRES unchanged")
        self.assertEqual(h.lib.host_chop_mode(), chop, "chopper unchanged")

    def test_zero_id_noop_renewal(self):
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        deadline0 = self._auth_deadline(0)
        self.assertEqual(self._renew(0, 0), MOTOR_OK)
        self.assertEqual(self._auth_id(0), 42, "auth id unchanged")
        self.assertEqual(self._auth_deadline(0), deadline0, "deadline unchanged")

    def test_wrong_id_rejected(self):
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        deadline0 = self._auth_deadline(0)
        self.assertEqual(self._renew(0, 99), MOTOR_ERR_INVALID_AUTHORIZATION)
        self.assertEqual(self._auth_id(0), 42, "auth id unchanged")
        self.assertEqual(self._auth_deadline(0), deadline0, "deadline unchanged")

    # ── expiry boundary ─────────────────────────────────────────────────────

    def test_renewal_before_expiry_succeeds(self):
        # Renew shortly before the deadline (still within the half-open validity interval).
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        deadline = self._auth_deadline(0)
        self._wait_time(deadline - 20000)   # ~20 ms virtual before expiry
        self.assertLess(self._now(), deadline, "still before the deadline")
        self.assertEqual(self._renew(0, 42), MOTOR_OK)

    def test_renewal_at_or_after_expiry_rejected(self):
        # The half-open interval makes `now >= deadline` expired.  This test establishes the
        # at-or-after observation; the exact `now == deadline` instant is not asserted
        # (a clock-freeze seam would be required, which is not introduced).
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        deadline = self._auth_deadline(0)
        self._wait_time(deadline)
        self.assertEqual(self._renew(0, 42), MOTOR_ERR_INVALID_AUTHORIZATION)

    def test_late_renewal_does_not_restore_motion(self):
        # After the coordinator has processed the expiry, a late renewal is rejected and the
        # axis stays stationary.
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        h.wait_until(lambda: self._auth_id(0) == 0, 3.0, "authorization expired")
        ra_settled = h.lib.host_ra_steps()
        self.assertEqual(self._renew(0, 42), MOTOR_ERR_INVALID_AUTHORIZATION)
        time.sleep(0.05)
        self.assertEqual(h.lib.host_ra_steps(), ra_settled, "no motion restored")

    # ── replacement ─────────────────────────────────────────────────────────

    def test_replacement_invalidates_previous(self):
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.8, 43), MOTOR_OK)
        self.assertEqual(self._auth_id(0), 43)
        self.assertEqual(self._renew(0, 42), MOTOR_ERR_INVALID_AUTHORIZATION)
        self.assertEqual(self._renew(0, 43), MOTOR_OK)

    def test_rejected_replacement_preserves_previous(self):
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        deadline0 = self._auth_deadline(0)
        reject = self._rejecting_velocity()
        self.assertEqual(self._authorize(0, reject, 43), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._auth_id(0), 42, "auth id preserved")
        self.assertEqual(self._auth_deadline(0), deadline0, "deadline preserved")
        self.assertEqual(self._renew(0, 42), MOTOR_OK, "previous authorization still valid")

    # ── MoveAxis functional ceiling (E522) ───────────────────────────────────

    def test_ceiling_admits_signed_within_range(self):
        # Both signs within the functional ceiling are admitted.
        self.assertEqual(self._authorize(0, +1.5, 42), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)
        self.assertEqual(self._authorize(0, -1.5, 43), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)

    def test_ceiling_inclusive_boundary(self):
        # The boundary ±2.0 deg/s is inclusive (admitted, not rejected).
        self.assertEqual(self._authorize(0, +2.0, 42), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)
        self.assertEqual(self._authorize(0, -2.0, 43), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)

    def test_ceiling_rejects_immediately_above(self):
        # Values immediately above the ceiling are OUT_OF_RANGE, on both signs, with no side
        # effect (no session, no authorization, no movement).
        h = self.h
        self.assertEqual(self._authorize(0, 2.01, 42), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._authorize(0, -2.01, 42), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._auth_id(0), 0, "no authorization established")
        self.assertEqual(h.lib.host_ra_steps(), 0, "no movement")

    def test_ceiling_rejected_replacement_preserves_authorization(self):
        # A rejected above-ceiling replacement preserves the existing authorization, its
        # deadline and its renewability (E522: rejection must not modify existing valid motion
        # or authorization).
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        deadline0 = self._auth_deadline(0)
        self.assertEqual(self._authorize(0, 2.5, 43), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._auth_id(0), 42, "auth id preserved")
        self.assertEqual(self._auth_deadline(0), deadline0, "deadline preserved")
        self.assertEqual(self._renew(0, 42), MOTOR_OK, "previous authorization still valid")

    def test_ceiling_rejects_nonfinite(self):
        # A non-finite velocity is OUT_OF_RANGE before any side effect (finite-value
        # validation preserved).
        h = self.h
        self.assertEqual(self._authorize(0, float("nan"), 42), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._authorize(0, float("inf"), 42), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._auth_id(0), 0, "no authorization established")
        self.assertEqual(h.lib.host_ra_steps(), 0, "no movement")

    # ── independent axes ────────────────────────────────────────────────────

    def test_independent_axis_renewal_outcomes(self):
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        self.assertEqual(self._authorize(1, 0.5, 43), MOTOR_OK)
        self.assertEqual(self._auth_id(0), 42)
        self.assertEqual(self._auth_id(1), 43)
        self.assertEqual(self._renew(0, 42), MOTOR_OK)
        self.assertEqual(self._renew(1, 43), MOTOR_OK)
        self.assertEqual(self._renew(0, 43), MOTOR_ERR_INVALID_AUTHORIZATION)

    def test_one_axis_expiry_preserves_other(self):
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        ra_deadline = self._auth_deadline(0)
        # Authorize DEC just before RA's expiry so its deadline is clearly later.
        self._wait_time(ra_deadline - 50000)
        self.assertEqual(self._authorize(1, 0.5, 43), MOTOR_OK)
        self.assertGreater(self._auth_deadline(1), ra_deadline)
        # RA expires first; the coordinator removes only RA's manual component.
        h.wait_until(lambda: self._auth_id(0) == 0, 3.0, "RA authorization expired")
        self.assertEqual(self._auth_id(1), 43, "DEC authorization preserved")
        self.assertGreater(self._auth_deadline(1), self._now(), "DEC deadline still future")
        self._wait_move(1)  # DEC keeps moving under its own authorization

    # ── component preservation on expiry ────────────────────────────────────

    def test_axis_cancellation_preserves_other(self):
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        self.assertEqual(self._authorize(1, 0.5, 43), MOTOR_OK)
        # Cancel RA only.
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)
        self.assertEqual(self._auth_id(0), 0, "RA authorization invalidated")
        self.assertEqual(self._auth_id(1), 43, "DEC authorization preserved")
        self._wait_move(1)

    # ── session lifecycle ───────────────────────────────────────────────────

    def test_maintained_survives_manual_expiry(self):
        h = self.h
        self.assertEqual(h.lib.host_continuous_begin(), 1)
        self.assertEqual(h.lib.host_continuous_set_base(1.0, 0.0), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING)
        h.wait_until(lambda: self._auth_id(0) == 0, 3.0, "manual authorization expired")
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING, "session survives expiry")
        ra0 = h.lib.host_ra_steps()
        h.wait_until(lambda: h.lib.host_ra_steps() != ra0, 1.0, "base tracking continues")

    def test_nonmaintained_terminates_after_final_correction(self):
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING)
        h.wait_status(STATUS_READY, timeout=3.0)
        self.assertEqual(self._auth_id(0), 0, "authorization cleared")

    # ── global termination ──────────────────────────────────────────────────

    def test_stop_invalidates_authorizations(self):
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        self.assertEqual(self._authorize(1, 0.5, 43), MOTOR_OK)
        self.assertEqual(h.lib.host_mount_stop(), 1)
        self.assertEqual(self._auth_id(0), 0)
        self.assertEqual(self._auth_id(1), 0)
        self.assertEqual(self._renew(0, 42), MOTOR_ERR_INVALID_AUTHORIZATION)

    def test_hardware_fault_invalidates_authorizations(self):
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_enter_hardware_fault(), 1)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR, "fault latched")
        self.assertEqual(self._renew(0, 42), MOTOR_ERR_INVALID_AUTHORIZATION)

    def test_fault_clears_admitted_authorization_record(self):
        # E483: the fault clears the admitted authorization record atomically with the ERROR
        # latch (motors_continuous_reset_locked), not merely via the renewal ERROR check.  This
        # discriminates the reset path from a renewal that is only rejected because status==ERROR.
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        self.assertEqual(self._auth_id(0), 42, "authorization admitted")
        self.assertEqual(h.lib.host_enter_hardware_fault(), 1)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR)
        self.assertEqual(self._auth_id(0), 0, "the fault cleared the authorization record")

    def test_unexpected_limit_invalidates_authorizations(self):
        h = self.h
        # A fast-but-admissible manual velocity (2.0 deg/s, the MoveAxis functional ceiling,
        # below the 2.5 deg/s continuous ceiling) with the limit close to the origin so RA
        # reaches it (0.2 deg in ~100 ms) well before the 250 ms authorization expires — a
        # margin larger than the coordinator's 50 ms poll, so the injected limit (not lease
        # expiry) deterministically terminates the move across host clock ratios.
        self.assertEqual(self._authorize(0, 2.0, 42), MOTOR_OK)
        h.lib.host_gen_set_ra_max_limit(0.2)
        h.wait_status(STATUS_READY, timeout=5.0)
        # The LIMIT termination (not lease expiry) is responsible for invalidating the
        # authorization: expiry leaves termination_reason NONE.
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT,
                         "the injected limit must terminate the movement, not lease expiry")
        self.assertEqual(self._auth_id(0), 0)
        self.assertEqual(self._renew(0, 42), MOTOR_ERR_INVALID_AUTHORIZATION)
        # Proximity to the injected limit (0.2°) and below the ~0.5° expiry point.
        ra_deg = h.lib.host_ra_steps() / self._steps_per_deg()
        self.assertGreater(ra_deg, 0.1, "RA reached the injected limit")
        self.assertLess(ra_deg, 0.5, "RA stopped at the limit (0.2°), not at expiry (~0.5°)")

    def test_limit_not_erased_by_expiry(self):
        # Production safety invariant (K.3.137): an already-occurring limit termination
        # (GEN_FINISH_LIMIT already recorded by the generator) must not be erased when the
        # authorization expiry is processed before coordinator finalization.  The expiry's
        # velocity update resets the generator finish, so the coordinator publishes TERM_NONE
        # instead of TERM_LIMIT.  This test forces the ordering deterministically and verifies
        # the boundary guard in gen_axis_load_velocity preserves the finish.
        h = self.h
        self.assertEqual(self._authorize(0, 2.0, 42), MOTOR_OK)
        h.lib.host_force_limit_and_expire(0)   # atomically: limit occurred, then expiry
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT,
                         "an already-occurring limit must not be erased by expiry")
        self.assertEqual(self._auth_id(0), 0, "authorization invalidated by the limit")

    def test_limit_terminates_both_axis_manuals(self):
        # A limit on one axis with renewable manual motion on both axes terminates the whole
        # session: both authorizations are invalidated, both axes stop, and the reference stays
        # valid (TERM_LIMIT, not TERM_NONE/TERM_FAULT, and position is not marked uncertain).
        h = self.h
        self.assertEqual(self._authorize(0, 2.0, 42), MOTOR_OK)   # RA manual
        self.assertEqual(self._authorize(1, 1.0, 43), MOTOR_OK)   # DEC manual
        h.lib.host_gen_force_limit_finish(0)                      # RA hits a limit
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT)
        self.assertEqual(self._auth_id(0), 0, "RA authorization invalidated")
        self.assertEqual(self._auth_id(1), 0, "DEC authorization invalidated")
        self.assertEqual(h.lib.host_move_axis_ra_active(), 0, "RA manual cleared")
        self.assertEqual(h.lib.host_move_axis_dec_active(), 0, "DEC manual cleared")
        self.assertEqual(h.lib.host_position_uncertain(), 0, "reference stays valid")

    def test_limit_preserved_during_base_update(self):
        # The boundary guard in gen_axis_load_velocity is caller-independent: a pending limit
        # finish survives an ordinary base-velocity update (not only the expiry caller).
        h = self.h
        self.assertEqual(h.lib.host_tracking_start(1.0, 0.0, 7), MOTOR_OK)  # maintained, base 1.0
        h.lib.host_gen_force_limit_finish(0)   # RA hits a limit
        self.assertEqual(h.lib.host_tracking_start(0.5, 0.0, 8), MOTOR_OK)  # ordinary base update
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT,
                         "the base update must not erase the pending limit")
        self.assertEqual(h.lib.host_tracking_maintained(), 0, "maintained tracking terminated")

    def test_ordinary_expiry_without_limit(self):
        # Ordinary authorization expiry (no limit) must still terminate the session with
        # TERM_NONE and invalidate the authorization: the limit-preservation guard must not
        # change the normal expiry path.
        h = self.h
        self.assertEqual(self._authorize(0, 2.0, 42), MOTOR_OK)
        h.lib.host_move_axis_expire_now(0)   # expire the authorization (no limit)
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_termination_reason(), 0,
                         "ordinary expiry leaves TERM_NONE")
        self.assertEqual(self._auth_id(0), 0, "authorization invalidated")
        self.assertEqual(h.lib.host_move_axis_ra_active(), 0, "manual component removed")

    def test_session_replacement_selective_invalidation(self):
        # E467: session replacement removes only the renewable manual component, preserving
        # an unrelated manual component on the other axis.
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)  # RA renewable
        # A manual component on DEC without a renewable authorization.
        self.assertEqual(h.lib.host_continuous_set_manual(1.0, 0.5), MOTOR_OK)
        self.assertEqual(self._auth_id(1), 0, "DEC has no renewable authorization")
        h.lib.host_move_axis_invalidate_auths()
        self.assertEqual(self._auth_id(0), 0, "RA authorization cleared")
        self.assertEqual(self._auth_id(1), 0)
        self._wait_move(1)  # DEC's unrelated manual component is preserved

    def test_session_replacement_noop_without_auth(self):
        # E467: with no renewable authorization, the invalidation is a no-operation.
        h = self.h
        self.assertEqual(h.lib.host_continuous_begin(), 1)
        self.assertEqual(h.lib.host_continuous_set_base(1.0, 0.0), MOTOR_OK)
        h.lib.host_move_axis_invalidate_auths()
        self._wait_move(0)  # base tracking unaffected

    def test_no_stale_authorization_after_reset(self):
        h = self.h
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        h.reset()
        self.assertEqual(self._auth_id(0), 0)
        self.assertEqual(self._renew(0, 42), MOTOR_ERR_INVALID_AUTHORIZATION)

    def test_v2_manual_movement_unaffected(self):
        # MOUNT v2 MoveAxis has no renewable authorization: a nonzero manual component
        # without an authorization is never expired (E461), and it keeps moving well past
        # the authorization lifetime in the simulated time domain.
        h = self.h
        self.assertEqual(h.lib.host_mount_move_axis_speed(1.0, 0.0), 1)
        self.assertEqual(self._auth_id(0), 0, "v2 MoveAxis does not establish authorization")
        self._wait_move(0)
        now0 = self._now()
        self._wait_time(now0 + (AUTH_MS + 50) * 1000)  # past the authorization lifetime
        self._wait_move(0)  # still moving: no renewable expiry applied to v2 manual


if __name__ == "__main__":
    unittest.main()
