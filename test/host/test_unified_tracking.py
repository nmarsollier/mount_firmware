"""Host tests — unified continuous motion (ASTRO01.7.2, D15/D16/D22/D23/D29).

The production motors layer composes one continuous velocity per axis as
`effective = base + manual`, with the timed correction owned by the generator.  The
MOUNT v2 entry points preserve their legacy behavior; these tests exercise the internal
additive mechanism directly through the host-only surface.

These tests target the **Dynamic** configuration (the full `max_continuous_dps` ceiling):
the composition ceiling is configuration-owned, and the 2.5 °/s Dynamic ceiling is the
binding rejection for the fixtures here.  Fine-configuration selection and its 0.26 °/s
ceiling are covered in `test_tracking_resolution.py` / `test_tracking_start.py`.  Direction
and magnitude are verified through the generator's authoritative executed position;
rejection fixtures are derived from the continuous ceiling and the *active* pulse-budget
capacity, never from a caller-owned selection input.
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

STATUS_READY = 0
STATUS_TRACKING = 2
STATUS_ERROR = 4


class UnifiedTrackingTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    # ── helpers ─────────────────────────────────────────────────────────────

    def _begin(self):
        # Establish a Dynamic maintained continuous session (test-only low-level entry that
        # bypasses the TRACKING state/position-uncertainty gate), so the composition tests
        # below exercise the full Dynamic ceiling (max_continuous_dps).  Each test's first
        # _apply re-sets the base/manual.
        self.assertEqual(self.h.lib.host_continuous_begin_dynamic(), 1)

    def _begin_moveaxis(self, manual_ra, manual_dec):
        return self.h.lib.host_continuous_begin_moveaxis(manual_ra, manual_dec)

    def _apply(self, base_ra, base_dec, manual_ra, manual_dec):
        return self.h.lib.host_continuous_apply(base_ra, base_dec, manual_ra, manual_dec)

    def _set_manual(self, manual_ra, manual_dec):
        return self.h.lib.host_continuous_set_manual(manual_ra, manual_dec)

    def _set_base(self, base_ra, base_dec):
        return self.h.lib.host_continuous_set_base(base_ra, base_dec)

    def _guide(self, axis, offset_dps, duration_ms):
        return self.h.lib.host_motors_guide(axis, offset_dps, duration_ms)

    def _steps_per_deg(self):
        """Canonical steps per degree (deg/s -> steps/s), matching the firmware scale."""
        return (self.h.canonical_microsteps() * self.h.lib.host_gear_ratio()
                / self.h.lib.host_full_step_deg())

    def _capacity(self):
        """Largest |velocity| (deg/s) that fits the ACTIVE resolution's pulse budget."""
        mres = self.h.lib.host_microsteps_active()
        self.assertGreater(mres, 0, "the active resolution must be set")
        steps_per_dps = self.h.lib.host_gear_ratio() / self.h.lib.host_full_step_deg()
        return self.h.pulse_budget_hz() / (steps_per_dps * mres)

    def _effective_capacity(self):
        """The binding admissible capacity: min(pulse budget, configuration ceiling).

        In the Dynamic configuration the pulse budget has headroom above the continuous
        ceiling (max_continuous_dps), so the ceiling is the binding rejection."""
        return min(self._capacity(), self.h.lib.host_max_continuous_dps())

    def _rejecting_velocity(self):
        """2× the active capacity: a blunt rejection that exceeds every combination."""
        return self._capacity() * 2.0

    def _wait_move(self, axis):
        getter = self.h.lib.host_ra_steps if axis == 0 else self.h.lib.host_dec_steps
        start = getter()
        self.h.wait_until(lambda: getter() != start, 1.0, f"axis {axis} moves")

    def _assert_only_combo_exceeds(self, cap, b, m, p, exceed_combo):
        """Independently verify which of B / B+M / B+P / B+M+P exceed `cap` (the binding
        admissible capacity, the continuous ceiling)."""
        combos = {"B": abs(b), "B+M": abs(b + m), "B+P": abs(b + p),
                  "B+M+P": abs(b + m + p)}
        for name, mag in combos.items():
            if name == exceed_combo:
                self.assertGreater(mag, cap, f"fixture: {name} must exceed capacity")
            else:
                self.assertLessEqual(mag, cap, f"fixture: {name} must fit capacity")

    # ── signed base velocities ──────────────────────────────────────────────

    def test_signed_base_velocities_opposite_signs(self):
        h = self.h
        self._begin()
        self.assertEqual(self._apply(1.0, -1.0, 0.0, 0.0), MOTOR_OK)

        ra0 = h.lib.host_ra_steps()
        dec0 = h.lib.host_dec_steps()
        h.wait_until(lambda: h.lib.host_ra_steps() != ra0
                             and h.lib.host_dec_steps() != dec0, 1.0, "both axes move")
        self.assertGreater(h.lib.host_ra_steps(), ra0, "RA must move positive")
        self.assertLess(h.lib.host_dec_steps(), dec0, "DEC must move negative")

    def test_continuous_ceiling_bounds_base_velocity(self):
        # The continuous ceiling (max_continuous_dps) is the binding hard limit.  The
        # resolution is fixed at the approved per-profile value (dynamic_mres).  A velocity
        # at the ceiling is admitted; one above it is rejected before any side effect.
        h = self.h
        self._begin()
        ceiling = h.lib.host_max_continuous_dps()
        self.assertEqual(self._apply(ceiling, 0.0, 0.0, 0.0), MOTOR_OK)
        self._wait_move(0)
        self.assertEqual(self._apply(ceiling * 1.1, 0.0, 0.0, 0.0),
                         MOTOR_ERR_OUT_OF_RANGE)

    def test_reject_base_exceeding_capacity(self):
        self._begin()
        v = self._rejecting_velocity()
        self.assertEqual(self._apply(v, 0.0, 0.0, 0.0), MOTOR_ERR_OUT_OF_RANGE)

    def test_reject_base_plus_manual_exceeding_capacity(self):
        self._begin()
        self.assertEqual(self._apply(0.1, 0.0, 0.0, 0.0), MOTOR_OK)
        v = self._rejecting_velocity()
        self.assertEqual(self._set_manual(v - 0.1, 0.0), MOTOR_ERR_OUT_OF_RANGE)

    def test_reject_base_plus_timed_exceeding_capacity(self):
        self._begin()
        self.assertEqual(self._apply(0.1, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, 0.1, 1000), MOTOR_OK)
        v = self._rejecting_velocity()
        self.assertEqual(self._set_base(v - 0.1, 0.0), MOTOR_ERR_OUT_OF_RANGE)

    def test_reject_base_plus_manual_plus_timed_exceeding_capacity(self):
        self._begin()
        self.assertEqual(self._apply(0.1, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, 0.1, 1000), MOTOR_OK)
        v = self._rejecting_velocity()
        self.assertEqual(self._set_manual(v - 0.1, 0.0), MOTOR_ERR_OUT_OF_RANGE)

    # ── D22 discriminating fixtures ─────────────────────────────────────────

    def _assert_d22_rejection(self, b_fraction, m_fraction, p_fraction, exceed_combo):
        """Admit a preceding state (base=0, manual=0, timed P), then apply a candidate
        whose only exceeding combination is `exceed_combo`."""
        h = self.h
        cap = self._effective_capacity()
        b = b_fraction * cap
        m = m_fraction * cap
        p = p_fraction * cap
        # Independent precondition: only the target combination exceeds the capacity.
        self._assert_only_combo_exceeds(cap, b, m, p, exceed_combo)

        # Preceding admitted state: a zero effective velocity (axes running) with the
        # timed correction armed.  The zero velocity locks the active MRES in the
        # generator so the candidate is validated against it.
        self.assertEqual(self._apply(0.0, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, p, 1000), MOTOR_OK)
        # The candidate update is what produces the rejection.
        self.assertEqual(self._apply(b, 0.0, m, 0.0), MOTOR_ERR_OUT_OF_RANGE)
        # The preceding timed correction is preserved.
        self.assertEqual(h.lib.host_guiding(), 1,
                         "the preceding timed correction must be preserved")

    def test_reject_only_base(self):
        self._begin()
        self._assert_d22_rejection(1.2, -0.3, -0.3, "B")

    def test_reject_only_base_plus_manual(self):
        self._begin()
        self._assert_d22_rejection(0.8, 0.4, -0.3, "B+M")

    def test_reject_only_base_plus_timed(self):
        self._begin()
        self._assert_d22_rejection(0.8, -0.4, 0.4, "B+P")

    def test_reject_only_base_plus_manual_plus_timed(self):
        self._begin()
        self._assert_d22_rejection(0.6, 0.3, 0.3, "B+M+P")

    # ── additive manual corrections ─────────────────────────────────────────

    def test_additive_manual_reverses_direction(self):
        h = self.h
        self._begin()
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)   # base +1
        self._wait_move(0)
        self.assertEqual(self._set_manual(-2.0, 0.0), MOTOR_OK)  # effective -1

        # The DIR change is deferred by the in-flight STEP/DIR hold, so the first
        # position change after the command may still be in the old direction.  Record a
        # post-command peak and wait for the position to actually drop below it.
        ra_peak = h.lib.host_ra_steps()
        h.wait_until(lambda: h.lib.host_ra_steps() < ra_peak, 2.0,
                     "RA reverses below the post-command peak")
        self.assertLess(h.lib.host_ra_steps(), ra_peak,
                        "the effective velocity must be negative")

    def test_manual_cancellation_preserves_base_and_timed(self):
        # A non-zero manual update, then manual cancellation, while a timed correction is
        # active, preserves the base component, the timed correction and the fixed
        # configuration (MRES/chopper).
        h = self.h
        self._begin()
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, 0.1, 1000), MOTOR_OK)  # P = 0.1
        mres = h.lib.host_microsteps_active()
        chop = h.lib.host_chop_mode()
        self.assertEqual(self._set_manual(0.5, 0.0), MOTOR_OK)   # +manual (non-zero update)
        self.assertEqual(h.lib.host_guiding(), 1, "timed correction must survive manual update")
        self.assertEqual(self._set_manual(0.0, 0.0), MOTOR_OK)   # manual cancelled
        self.assertEqual(h.lib.host_guiding(), 1, "timed correction must survive")
        self.assertEqual(h.lib.host_microsteps_active(), mres, "MRES stays fixed")
        self.assertEqual(h.lib.host_chop_mode(), chop, "chopper stays fixed")
        self._wait_move(0)
        self.assertGreater(h.lib.host_ra_steps(), 0, "base velocity must still move RA")

    # ── timed correction component updates ──────────────────────────────────

    def test_base_plus_timed_composition(self):
        # Base + timed compose (manual is mutually exclusive with timed under checkpoint 2):
        # the executed displacement over the timed correction's duration = (B+P)·T.
        h = self.h
        B, P = 0.5, 0.5
        duration_ms = 1000
        self._begin()
        self.assertEqual(self._apply(B, 0.0, 0.0, 0.0), MOTOR_OK)   # base
        ra0 = h.lib.host_ra_steps()
        self.assertEqual(self._guide(0, P, duration_ms), MOTOR_OK)    # +timed
        self.assertEqual(h.lib.host_guiding(), 1)
        h.wait_not_guiding(timeout=5.0)
        ra1 = h.lib.host_ra_steps()

        expected = (B + P) * (duration_ms / 1000.0) * self._steps_per_deg()
        self.assertGreater(expected, 0.0)
        self.assertAlmostEqual(ra1 - ra0, expected, delta=expected * 0.10)

    def test_hot_base_update_while_timed_active(self):
        h = self.h
        self._begin()
        self.assertEqual(self._apply(0.5, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, 0.1, 1000), MOTOR_OK)
        mres = h.lib.host_microsteps_active()
        self.assertEqual(h.lib.host_continuous_set_base(1.0, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1, "timed correction must survive hot base")
        self.assertEqual(h.lib.host_microsteps_active(), mres, "MRES must stay fixed")

    def test_invalid_timed_replacement_preserves_previous(self):
        # An invalid replacement must leave the original correction's magnitude, remaining
        # lifetime and executed displacement intact.
        h = self.h
        P = 0.5
        duration_ms = 1000
        self._begin()
        self.assertEqual(self._apply(0.0, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, P, duration_ms), MOTOR_OK)
        ra0 = h.lib.host_ra_steps()
        reject = self._rejecting_velocity()
        self.assertEqual(self._guide(0, reject, 1000), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_guiding(), 1,
                         "the previous correction must be preserved")
        # The original correction still runs to its original expiry and displacement.
        h.wait_not_guiding(timeout=5.0)
        ra1 = h.lib.host_ra_steps()
        expected = P * (duration_ms / 1000.0) * self._steps_per_deg()
        self.assertAlmostEqual(ra1 - ra0, expected, delta=expected * 0.10)

    def test_independent_axis_guide_expiry(self):
        # D19: timed corrections are independent per axis — each axis moves by its own
        # correction over its own duration, and the two expire independently.
        h = self.h
        ra_P, ra_dur = 0.5, 2000
        dec_P, dec_dur = 0.5, 500
        self._begin()
        self.assertEqual(self._apply(0.0, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, ra_P, ra_dur), MOTOR_OK)
        self.assertEqual(self._guide(1, dec_P, dec_dur), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        ra0 = h.lib.host_ra_steps()
        dec0 = h.lib.host_dec_steps()

        steps_per_deg = self._steps_per_deg()
        dec_expected = dec_P * (dec_dur / 1000.0) * steps_per_deg
        ra_expected = ra_P * (ra_dur / 1000.0) * steps_per_deg

        # Intermediate condition: DEC's shorter correction expires first.  Wait until DEC
        # has essentially completed its displacement while RA (the longer correction) is
        # still active.
        h.wait_until(lambda: h.lib.host_dec_steps() - dec0 >= dec_expected * 0.99,
                     3.0, "DEC correction essentially complete")
        self.assertEqual(h.lib.host_guiding(), 1,
                         "RA still guiding after DEC's shorter correction ends")

        # Both corrections eventually expire.
        h.wait_not_guiding(timeout=5.0)
        ra1 = h.lib.host_ra_steps()
        dec1 = h.lib.host_dec_steps()
        self.assertAlmostEqual(dec1 - dec0, dec_expected, delta=dec_expected * 0.10)
        self.assertAlmostEqual(ra1 - ra0, ra_expected, delta=ra_expected * 0.10)

    # ── hot updates and fixed configuration ─────────────────────────────────

    def test_hot_update_preserves_mres_and_chopper(self):
        h = self.h
        self._begin()
        mres = h.lib.host_microsteps_active()
        chop = h.lib.host_chop_mode()
        self.assertEqual(self._apply(0.5, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_continuous_set_base(1.0, 0.0), MOTOR_OK)
        self.assertEqual(self._set_manual(0.5, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_microsteps_active(), mres)
        self.assertEqual(h.lib.host_chop_mode(), chop)

    # ── atomic rejection ────────────────────────────────────────────────────

    def test_atomic_two_axis_rejection(self):
        # A two-axis candidate with an invalid DEC velocity and a *different* valid RA
        # velocity is rejected atomically: RA preserves its previously admitted velocity
        # (not the candidate), and DEC stays unchanged.
        h = self.h
        self._begin()
        self.assertEqual(self._apply(0.1, 0.0, 0.0, 0.0), MOTOR_OK)  # RA 0.1 admitted
        self._wait_move(0)

        v = self._rejecting_velocity()
        self.assertEqual(self._apply(0.3, v, 0.0, 0.0), MOTOR_ERR_OUT_OF_RANGE)

        # The rejected DEC component must not have been published.
        self.assertEqual(h.lib.host_dec_steps(), 0,
                         "the rejected DEC component must not be published")
        # Verify RA keeps its previously admitted 0.1 (not the rejected 0.3): measure the
        # RA displacement over a timed correction of known (deterministic virtual) duration.
        # If the candidate 0.3 had been published, the displacement would be ~2x larger.
        P = 0.1
        duration_ms = 1000
        self.assertEqual(self._guide(0, P, duration_ms), MOTOR_OK)
        ra0 = h.lib.host_ra_steps()
        h.wait_not_guiding(timeout=5.0)
        ra1 = h.lib.host_ra_steps()
        expected = (0.1 + P) * (duration_ms / 1000.0) * self._steps_per_deg()
        self.assertAlmostEqual(ra1 - ra0, expected, delta=expected * 0.10)

    # ── maintained / non-maintained lifecycle ───────────────────────────────

    def test_maintained_session_survives_zero_effective(self):
        h = self.h
        self._begin()
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(self._set_manual(-1.0, 0.0), MOTOR_OK)  # effective 0
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING,
                         "session must stay TRACKING at zero effective velocity")
        self.assertEqual(self._set_manual(0.0, 0.0), MOTOR_OK)   # resume base
        self._wait_move(0)

    # ── session preconditions and admission ─────────────────────────────────

    def test_apply_without_session_rejected(self):
        # The production mechanism enforces the session precondition: no continuous
        # velocity may be published outside an admitted session.
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_ERR_NOT_READY)
        self.assertEqual(self._set_manual(0.5, 0.0), MOTOR_ERR_NOT_READY)
        self.assertEqual(self._set_base(0.5, 0.0), MOTOR_ERR_NOT_READY)

    def test_rejected_initial_moveaxis_candidate_has_no_side_effects(self):
        # E456: a rejected initial manual candidate must preserve the motor configuration
        # (MRES/chopper), the movement state, the previously admitted components and the
        # generator state — the rejection happens before any side effect.  The stimulus is a
        # manual velocity above the continuous ceiling (max_continuous_dps), which is genuinely
        # invalid under the approved contract.
        h = self.h
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        mres_before = h.lib.host_microsteps_active()
        chop_before = h.lib.host_chop_mode()

        exceed = h.lib.host_max_continuous_dps() + 0.5   # above the continuous ceiling

        self.assertEqual(self._begin_moveaxis(exceed, 0.0),
                         MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_status(), STATUS_READY, "status unchanged")
        self.assertEqual(h.lib.host_microsteps_active(), mres_before, "MRES unchanged")
        self.assertEqual(h.lib.host_chop_mode(), chop_before, "chopper unchanged")
        self.assertEqual(h.lib.host_ra_steps(), 0, "no RA movement")
        self.assertEqual(h.lib.host_dec_steps(), 0, "no DEC movement")
        # A subsequent valid session admits cleanly at the fixed continuous resolution.
        self._begin()
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)

    def test_nonfinite_candidate_rejected_without_side_effects(self):
        # A non-finite base or manual velocity in the initial candidate is rejected before
        # any side effect (finite-value validation preserved), still READY with no fault.
        h = self.h
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        mres_before = h.lib.host_microsteps_active()
        self.assertEqual(self._begin_moveaxis(float("nan"), 0.0), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._begin_moveaxis(float("inf"), 0.0), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_status(), STATUS_READY, "status unchanged")
        self.assertEqual(h.lib.host_microsteps_active(), mres_before, "MRES unchanged")
        self.assertEqual(h.lib.host_has_hardware_fault(), 0)
        self._begin()

    # ── global termination / cleanup ────────────────────────────────────────

    def test_failed_initial_tracking_publication_resets_session(self):
        # E482: a base-publication failure after the session is established must not leave a
        # partially admitted session.  Latch only the generator ERROR (s_error) so the velocity
        # load is rejected without putting the motors into ERROR; TRACKING then establishes
        # the session, fails on the base publication, and must reset the session.
        h = self.h
        # No pre-existing motors fault: the fault below must be latched during the base
        # publication, which proves the session establishment was reached (the base publication
        # is only attempted while s_continuous_active is set), not an earlier rejection.
        self.assertEqual(h.lib.host_has_hardware_fault(), 0, "no pre-existing fault")
        h.lib.host_gen_enter_error()
        rc = h.lib.host_tracking_start(0.004, 0.0, 1)
        self.assertEqual(rc, MOTOR_ERR_HARDWARE_ERROR)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR, "the rejected load must fault")
        self.assertEqual(h.lib.host_has_hardware_fault(), 1,
                         "the fault is latched during base publication (session was established)")
        self.assertEqual(h.lib.host_tracking_maintained(), 0,
                         "the partially admitted session must be reset")

    def test_fault_clears_continuous_session(self):
        # E483: a hardware fault clears the continuous session atomically with the ERROR latch,
        # so the snapshot never reports stale tracking/manual components beside status == ERROR.
        # (Renewable-authorization cleanup is covered separately in
        # test_move_axis_authorization.py.)
        h = self.h
        self._begin()
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_tracking_maintained(), 1, "session established")
        self.assertEqual(h.lib.host_enter_hardware_fault(), 1)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR)
        self.assertEqual(h.lib.host_tracking_maintained(), 0,
                         "a fault must clear the continuous session")

    def test_global_stop_clears_admitted_components(self):
        # An explicit STOP while base and manual are admitted must clear every
        # admitted component, so a subsequent operation sees none of the stale state.
        h = self.h
        self._begin()
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(self._set_manual(0.5, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_motors_stop(), 0)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_guiding(), 0)
        # A fresh session then admits cleanly (no stale base/manual/timed).
        self._begin()
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)

    def test_unexpected_limit_terminates_continuous_session(self):
        # D18: an unexpected limit terminates the whole continuous session (base + manual),
        # clearing every admitted component (via the coordinator's non-finite limit branch).
        # Both axes are moving; RA reaches its limit.
        h = self.h
        self._begin()
        # Inject a RA max limit just ahead of the origin so RA is truncated before the far
        # default operational limit.
        h.lib.host_gen_set_ra_max_limit(2.0)
        # Base + manual on both axes; RA effective 1.0 deg/s reaches the 2.0 deg limit.
        self.assertEqual(self._apply(0.5, 0.5, 0.5, 0.5), MOTOR_OK)
        self._wait_move(0)
        self._wait_move(1)

        # RA hits the limit; the coordinator stops both axes and returns to READY.
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_guiding(), 0)

        # Both axes remain stationary after confirmed termination.
        ra_settled = h.lib.host_ra_steps()
        dec_settled = h.lib.host_dec_steps()
        time.sleep(0.1)
        self.assertEqual(h.lib.host_ra_steps(), ra_settled, "RA stationary after termination")
        self.assertEqual(h.lib.host_dec_steps(), dec_settled, "DEC stationary after termination")

        # The admitted components are cleared: a fresh session then admits cleanly.
        self._begin()
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)

    def test_power_loss_recovery_clears_admitted_components(self):
        # A power-loss ERROR → READY recovery must clear the admitted base/manual and the
        # continuous session, so no stale component survives into the recovered READY state.
        h = self.h
        self._begin()
        self.assertEqual(self._apply(1.25, 0.0, 1.25, 0.0), MOTOR_OK)  # B+M = 2.5 (ceiling)
        self.assertEqual(h.lib.host_tracking_maintained(), 1)
        h.lib.host_update_power(0)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR)
        h.lib.host_update_power(1)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_tracking_maintained(), 0,
                         "continuous session (base/manual) cleared by recovery")
        # A fresh session then admits cleanly at the ceiling (no stale components).
        self._begin()
        self.assertEqual(self._apply(1.25, 0.0, 1.25, 0.0), MOTOR_OK)


if __name__ == "__main__":
    unittest.main()
