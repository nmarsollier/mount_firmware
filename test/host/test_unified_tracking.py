"""Host tests — unified continuous motion (ASTRO01.7.2, D15/D16/D22/D23/D29).

The production motors layer composes one continuous velocity per axis as
`effective = base + manual`, with the timed correction owned by the generator.  The
MOUNT v2 entry points preserve their legacy behavior; these tests exercise the internal
additive mechanism directly through the host-only surface.

Direction and magnitude are verified through the generator's authoritative executed
position.  Rejection fixtures are derived from the mechanical profile and the *active*
pulse-budget capacity, never from a hard-coded dimensioning-to-rejection assumption.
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

    def _begin(self, max_expected_dps):
        self.assertEqual(self.h.lib.host_continuous_begin(max_expected_dps), 1)

    def _begin_moveaxis(self, max_expected_dps, manual_ra, manual_dec):
        return self.h.lib.host_continuous_begin_moveaxis(max_expected_dps, manual_ra, manual_dec)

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
        """The binding admissible capacity: min(pulse budget, continuous ceiling).

        On low-reduction mounts the pulse budget can exceed the 2.5 deg/s continuous
        ceiling, so the ceiling — not the pulse budget — is the binding rejection."""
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
        admissible capacity — the pulse-budget boundary on high-reduction mounts, the
        continuous ceiling on low-reduction mounts)."""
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
        self._begin(1.0)
        self.assertEqual(self._apply(1.0, -1.0, 0.0, 0.0), MOTOR_OK)

        ra0 = h.lib.host_ra_steps()
        dec0 = h.lib.host_dec_steps()
        h.wait_until(lambda: h.lib.host_ra_steps() != ra0
                             and h.lib.host_dec_steps() != dec0, 1.0, "both axes move")
        self.assertGreater(h.lib.host_ra_steps(), ra0, "RA must move positive")
        self.assertLess(h.lib.host_dec_steps(), dec0, "DEC must move negative")

    def test_velocity_above_dimensioning_accepted(self):
        # D29: max_expected_velocity_dps is a dimensioning input, not a hard limit.  A
        # velocity above the dimensioning is admitted when it still fits the selected MRES.
        h = self.h
        dimensioning = 0.5
        self._begin(dimensioning)
        cap = self._effective_capacity()
        # Pick a velocity between the dimensioning and the binding capacity, so it is
        # above the dimensioning yet genuinely admissible at the selected resolution.
        above = (dimensioning + cap) / 2.0
        self.assertGreater(above, dimensioning, "fixture: above the dimensioning")
        self.assertLess(above, cap, "fixture: below the active capacity")
        self.assertEqual(self._apply(above, 0.0, 0.0, 0.0), MOTOR_OK,
                         "a velocity above the dimensioning fits the selected MRES")
        self._wait_move(0)

    def test_reject_base_exceeding_budget(self):
        self._begin(0.5)
        v = self._rejecting_velocity()
        self.assertEqual(self._apply(v, 0.0, 0.0, 0.0), MOTOR_ERR_OUT_OF_RANGE)

    def test_reject_base_plus_manual_exceeding_budget(self):
        self._begin(0.5)
        self.assertEqual(self._apply(0.1, 0.0, 0.0, 0.0), MOTOR_OK)
        v = self._rejecting_velocity()
        self.assertEqual(self._set_manual(v - 0.1, 0.0), MOTOR_ERR_OUT_OF_RANGE)

    def test_reject_base_plus_timed_exceeding_budget(self):
        self._begin(0.5)
        self.assertEqual(self._apply(0.1, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, 0.1, 1000), MOTOR_OK)
        v = self._rejecting_velocity()
        self.assertEqual(self._set_base(v - 0.1, 0.0), MOTOR_ERR_OUT_OF_RANGE)

    def test_reject_base_plus_manual_plus_timed_exceeding_budget(self):
        self._begin(0.5)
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
        self._begin(0.5)
        self._assert_d22_rejection(1.2, -0.3, -0.3, "B")

    def test_reject_only_base_plus_manual(self):
        self._begin(0.5)
        self._assert_d22_rejection(0.8, 0.4, -0.3, "B+M")

    def test_reject_only_base_plus_timed(self):
        self._begin(0.5)
        self._assert_d22_rejection(0.8, -0.4, 0.4, "B+P")

    def test_reject_only_base_plus_manual_plus_timed(self):
        self._begin(0.5)
        self._assert_d22_rejection(0.6, 0.3, 0.3, "B+M+P")

    # ── additive manual corrections ─────────────────────────────────────────

    def test_additive_manual_reverses_direction(self):
        h = self.h
        self._begin(3.0)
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
        self._begin(3.0)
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

    def test_simultaneous_bmp_composition(self):
        # Base + manual + timed compose; the executed displacement over the timed
        # correction's (deterministic virtual) duration must equal (B+M+P)·T.  Omission of
        # any component would move the displacement by ~1/3, far beyond the tolerance.
        h = self.h
        B, M, P = 0.5, 0.5, 0.5
        duration_ms = 1000
        self._begin(3.0)
        self.assertEqual(self._apply(B, 0.0, 0.0, 0.0), MOTOR_OK)   # base
        self.assertEqual(self._set_manual(M, 0.0), MOTOR_OK)          # +manual
        ra0 = h.lib.host_ra_steps()
        self.assertEqual(self._guide(0, P, duration_ms), MOTOR_OK)    # +timed
        self.assertEqual(h.lib.host_guiding(), 1)
        h.wait_not_guiding(timeout=5.0)
        ra1 = h.lib.host_ra_steps()

        expected = (B + M + P) * (duration_ms / 1000.0) * self._steps_per_deg()
        self.assertGreater(expected, 0.0)
        self.assertAlmostEqual(ra1 - ra0, expected, delta=expected * 0.10)

    def test_hot_base_update_while_timed_active(self):
        h = self.h
        self._begin(3.0)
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
        self._begin(3.0)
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
        self._begin(3.0)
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
        self._begin(2.0)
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
        self._begin(0.5)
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
        self._begin(3.0)
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(self._set_manual(-1.0, 0.0), MOTOR_OK)  # effective 0
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING,
                         "session must stay TRACKING at zero effective velocity")
        self.assertEqual(self._set_manual(0.0, 0.0), MOTOR_OK)   # resume base
        self._wait_move(0)

    def test_nonmaintained_survives_timed_then_reaches_rest(self):
        # A MoveAxis-initiated (non-maintained) session stays active while a timed
        # correction survives the manual release, then reaches safe rest once the
        # correction ends.
        h = self.h
        self.assertEqual(self._begin_moveaxis(3.0, 1.0, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING,
                         "a MoveAxis-initiated session reports TRACKING")
        self.assertEqual(self._guide(0, 0.5, 500), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        # Release the manual correction; the timed correction must survive.
        self.assertEqual(self._set_manual(0.0, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1,
                         "timed correction must survive manual release")
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING,
                         "session stays active while the timed correction is active")
        # After the timed correction expires, the session reaches safe rest.
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_guiding(), 0)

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
        # generator state — the rejection happens before any side effect.
        h = self.h
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        mres_before = h.lib.host_microsteps_active()
        chop_before = h.lib.host_chop_mode()

        dimensioning = 0.5
        m = h.lib.host_microsteps_select(dimensioning)
        steps_per_dps = h.lib.host_gear_ratio() / h.lib.host_full_step_deg()
        cap = h.pulse_budget_hz() / (steps_per_dps * m)
        exceed = cap * 2.0   # exceeds the pulse budget at the dimensioning-selected MRES

        self.assertEqual(self._begin_moveaxis(dimensioning, exceed, 0.0),
                         MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_status(), STATUS_READY, "status unchanged")
        self.assertEqual(h.lib.host_microsteps_active(), mres_before, "MRES unchanged")
        self.assertEqual(h.lib.host_chop_mode(), chop_before, "chopper unchanged")
        self.assertEqual(h.lib.host_ra_steps(), 0, "no RA movement")
        self.assertEqual(h.lib.host_dec_steps(), 0, "no DEC movement")
        # A subsequent valid session admits cleanly.
        self._begin(3.0)
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)

    def test_invalid_dimensioning_rejected_without_side_effects(self):
        h = self.h
        for bad in (float("inf"), float("-inf"), float("nan"), -1.0, 1e9):
            self.assertEqual(h.lib.host_continuous_begin(bad), 0,
                             f"dimensioning {bad!r} must be rejected")
        # No movement/configuration side effect and no hardware fault: still READY, and a
        # valid begin afterwards succeeds.
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_has_hardware_fault(), 0)
        self._begin(1.0)

    # ── global termination / cleanup ────────────────────────────────────────

    def test_failed_initial_tracking_publication_resets_session(self):
        # E482: a base-publication failure after the session is established must not leave a
        # partially admitted session.  Latch only the generator ERROR (s_error) so the velocity
        # load is rejected without putting the motors into ERROR; TRACKING_START then establishes
        # the session, fails on the base publication, and must reset the session.
        h = self.h
        # No pre-existing motors fault: the fault below must be latched during the base
        # publication, which proves the session establishment was reached (the base publication
        # is only attempted while s_continuous_active is set), not an earlier rejection.
        self.assertEqual(h.lib.host_has_hardware_fault(), 0, "no pre-existing fault")
        h.lib.host_gen_enter_error()
        rc = h.lib.host_tracking_start(0.004, 0.0, 1.0, 1)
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
        self._begin(3.0)
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_tracking_maintained(), 1, "session established")
        self.assertEqual(h.lib.host_enter_hardware_fault(), 1)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR)
        self.assertEqual(h.lib.host_tracking_maintained(), 0,
                         "a fault must clear the continuous session")

    def test_global_stop_clears_admitted_components(self):
        # An explicit STOP while base, manual and timed are admitted must clear every
        # admitted component, so a subsequent operation sees none of the stale state.
        h = self.h
        self._begin(3.0)
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)
        self.assertEqual(self._set_manual(0.5, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, 0.5, 1000), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(h.lib.host_mount_stop(), 1)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_guiding(), 0)
        # A fresh session then admits cleanly (no stale base/manual/timed).
        self._begin(3.0)
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)

    def test_unexpected_limit_terminates_continuous_session(self):
        # D18: an unexpected limit terminates the whole continuous session (base + manual
        # + timed), clearing every admitted component (via the coordinator's non-finite
        # limit branch).  Both axes are moving; RA reaches its limit while its timed
        # correction is still active.
        h = self.h
        self._begin(3.0)
        # Inject a RA max limit just ahead of the origin so RA is truncated before the far
        # default operational limit.
        h.lib.host_gen_set_ra_max_limit(2.0)
        # Base + manual on both axes, a timed correction on RA.  RA effective 1.5 deg/s
        # reaches the 2.0 deg limit in ~1.33 s, before the 2.0 s timed correction expires.
        self.assertEqual(self._apply(0.5, 0.5, 0.5, 0.5), MOTOR_OK)
        self.assertEqual(self._guide(0, 0.5, 2000), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        self._wait_move(0)
        self._wait_move(1)

        # RA hits the limit; once the timed correction ends the generator reports the limit
        # finish and the coordinator stops both axes and returns to READY.
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_guiding(), 0)

        # Both axes remain stationary after confirmed termination.
        ra_settled = h.lib.host_ra_steps()
        dec_settled = h.lib.host_dec_steps()
        time.sleep(0.1)
        self.assertEqual(h.lib.host_ra_steps(), ra_settled, "RA stationary after termination")
        self.assertEqual(h.lib.host_dec_steps(), dec_settled, "DEC stationary after termination")

        # The admitted components are cleared: a fresh session then admits cleanly.
        self._begin(3.0)
        self.assertEqual(self._apply(1.0, 0.0, 0.0, 0.0), MOTOR_OK)

    def test_power_loss_recovery_clears_admitted_components(self):
        # A power-loss ERROR → READY recovery must clear the admitted base/manual, so a
        # subsequent guide is not rejected by a stale component.
        h = self.h
        self._begin(3.0)
        # B+M = 2.5 deg/s (the continuous ceiling): a stale base/manual that survives
        # recovery would make the subsequent guide's B+M+P (2.5 + 0.1 = 2.6) exceed the
        # ceiling and reject it — preserving the discrimination.
        self.assertEqual(self._apply(1.25, 0.0, 1.25, 0.0), MOTOR_OK)  # effective 2.5
        h.lib.host_update_power(0)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR)
        h.lib.host_update_power(1)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        # A small standalone guide (fits the finest resolution) must be admitted: a stale
        # base/manual from before the power loss would exceed the budget and reject it.
        self.assertEqual(self._guide(0, 0.1, 1000), MOTOR_OK,
                         "stale base/manual must not survive power-loss recovery")


if __name__ == "__main__":
    unittest.main()
