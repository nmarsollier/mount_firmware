"""Host tests — manual velocity saturation (MA09 CP3, D-MA09-01/D-MA09-02).

The applied manual component is `M_applied = clamp(M_requested, -L - B, L - B)`, where B is the
admitted base tracking velocity and L the active configuration ceiling; the effective velocity is
`B + M_applied`.  Requests above the independent manual ceiling (2.0 deg/s) are rejected, never
saturated.  A nonzero request that saturates to zero cancels its axis's manual component and
invalidates its authorization (D-MA09-02).  Renewal preserves the applied (saturated) component and
never restores an earlier unsaturated value.

These tests drive the production motors entry points and use independent expected numerical values
from the approved saturation formula.
"""
import unittest

from harness import Harness, STATUS_TRACKING, STATUS_READY, SIDEREAL_DPS

MOTOR_OK = 0
MOTOR_ERR_OUT_OF_RANGE = 2
MOTOR_ERR_INVALID_AUTHORIZATION = 7

CONFIG_FINE = 0
CONFIG_DYNAMIC = 1

TERM_LIMIT = 3


def _saturate(requested, base, ceiling):
    """The approved saturation formula (independent of the production implementation)."""
    lo = -ceiling - base
    hi = ceiling - base
    if requested < lo:
        return lo
    if requested > hi:
        return hi
    return requested


class SaturationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _fine_ceiling(self):
        return self.h.fine_max_dps()

    def _dynamic_ceiling(self):
        return self.h.lib.host_max_continuous_dps()

    def _manual_ceiling(self):
        return self.h.lib.host_max_manual_dps()

    def _begin(self, base_ra=0.0, base_dec=0.0):
        self.assertEqual(self.h.lib.host_tracking_start(base_ra, base_dec, 1), MOTOR_OK)
        self.h.wait_status(STATUS_TRACKING)

    def _authorize(self, axis, velocity, auth_id):
        return self.h.lib.host_move_axis_authorize(axis, velocity, auth_id)

    def _renew(self, axis, auth_id):
        return self.h.lib.host_move_axis_renew(axis, auth_id)

    def _auth_id(self, axis):
        return self.h.lib.host_move_axis_auth_id(axis)

    def _auth_deadline(self, axis):
        return self.h.lib.host_move_axis_auth_deadline(axis)

    def _vel(self, axis):
        return (self.h.lib.host_ra_velocity_dps() if axis == 0
                else self.h.lib.host_dec_velocity_dps())

    def _active(self, axis):
        return (self.h.lib.host_move_axis_ra_active() if axis == 0
                else self.h.lib.host_move_axis_dec_active())

    # ── A. manual admission and saturation ────────────────────────────────

    def test_within_capacity_no_saturation(self):
        # Fine, base 0.1, manual 0.1 -> 0.2 <= 0.26: applied unchanged.
        self._begin(0.1, 0.0)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), 0.2, places=6)

    def test_partial_saturation(self):
        # Fine, base 0.2, manual 0.1 -> 0.3 > 0.26: saturated to 0.06.
        self._begin(0.2, 0.0)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), self._fine_ceiling(), places=6)

    def test_negative_partial_saturation(self):
        # Fine, base -0.2, manual -0.1 -> -0.3 < -0.26: saturated to -0.06.
        self._begin(-0.2, 0.0)
        self.assertEqual(self._authorize(0, -0.1, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), -self._fine_ceiling(), places=6)

    def test_exact_boundary_no_saturation(self):
        # Fine, base 0.0, manual exactly at the ceiling: applied unchanged.
        self._begin(0.0, 0.0)
        self.assertEqual(self._authorize(0, self._fine_ceiling(), 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), self._fine_ceiling(), places=6)

    def test_manual_ceiling_equality_dynamic(self):
        # Dynamic (standalone MoveAxis selects Dynamic), manual 2.0 == manual ceiling: admitted.
        self.assertEqual(self._authorize(0, self._manual_ceiling(), 42), MOTOR_OK)
        self.assertEqual(self.h.lib.host_continuous_config(), CONFIG_DYNAMIC)
        self.assertAlmostEqual(self._vel(0), self._manual_ceiling(), places=6)

    def test_above_manual_ceiling_rejected(self):
        # A request above the independent manual ceiling is rejected, never saturated.
        self._begin(0.0, 0.0)
        self.assertEqual(self._authorize(0, self._manual_ceiling() + 0.01, 42),
                         MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._auth_id(0), 0, "no authorization established")
        self.assertEqual(self._active(0), 0, "no manual applied")

    def test_nonfinite_rejected(self):
        self._begin(0.0, 0.0)
        self.assertEqual(self._authorize(0, float("nan"), 42), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._authorize(0, float("inf"), 42), MOTOR_ERR_OUT_OF_RANGE)

    def test_dynamic_saturation(self):
        # Dynamic, base 2.0, manual 1.0 -> 3.0 > 2.5: saturated to 0.5.
        self._begin(2.0, 0.0)
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), self._dynamic_ceiling(), places=6)

    def test_both_axes_independently(self):
        # Fine, RA base 0.0 (manual saturated), DEC base 0.1 (manual within capacity).
        self._begin(0.0, 0.1)
        self.assertEqual(self._authorize(0, 0.3, 42), MOTOR_OK)   # RA saturated to 0.26
        self.assertEqual(self._authorize(1, 0.1, 43), MOTOR_OK)   # DEC 0.1 + 0.1 = 0.2
        self.assertAlmostEqual(self._vel(0), self._fine_ceiling(), places=6)
        self.assertAlmostEqual(self._vel(1), 0.2, places=6)
        self.assertEqual(self._auth_id(0), 42)
        self.assertEqual(self._auth_id(1), 43)

    # ── B. saturation to zero ─────────────────────────────────────────────

    def test_positive_saturation_to_zero(self):
        # Fine, base at the positive ceiling, positive manual -> saturates to zero.
        self._begin(self._fine_ceiling(), 0.0)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)
        self.assertEqual(self._active(0), 0, "manual component cancelled")
        self.assertEqual(self._auth_id(0), 0, "authorization invalidated")
        self.assertAlmostEqual(self._vel(0), self._fine_ceiling(), places=6,
                               msg="base preserved at the ceiling")

    def test_negative_saturation_to_zero(self):
        # Fine, base at the negative ceiling, negative manual -> saturates to zero.
        self._begin(-self._fine_ceiling(), 0.0)
        self.assertEqual(self._authorize(0, -0.1, 42), MOTOR_OK)
        self.assertEqual(self._active(0), 0, "manual component cancelled")
        self.assertEqual(self._auth_id(0), 0, "authorization invalidated")
        self.assertAlmostEqual(self._vel(0), -self._fine_ceiling(), places=6)

    def test_saturation_to_zero_preserves_other_axis(self):
        # RA saturates to zero; DEC manual + authorization are preserved.
        self._begin(self._fine_ceiling(), 0.0)
        self.assertEqual(self._authorize(1, 0.1, 43), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)   # RA -> zero
        self.assertEqual(self._auth_id(0), 0, "RA authorization invalidated")
        self.assertEqual(self._auth_id(1), 43, "DEC authorization preserved")

    # ── C. renewable authorization ────────────────────────────────────────

    def test_saturated_movement_establishes_authorization(self):
        self._begin(0.2, 0.0)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)   # saturated
        self.assertEqual(self._auth_id(0), 42, "authorization established for the saturated movement")

    def test_renewal_preserves_saturated_component(self):
        # Renewal extends the deadline but never re-applies the unsaturated requested velocity.
        self._begin(0.2, 0.0)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)   # saturated to 0.06
        before = self._vel(0)
        self.assertEqual(self._renew(0, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), before, places=6,
                               msg="renewal does not restore the unsaturated velocity")
        self.assertEqual(self._auth_id(0), 42)

    def test_saturation_to_zero_then_renewal_rejected(self):
        # After saturation to zero the authorization is gone; renewal is rejected.
        self._begin(self._fine_ceiling(), 0.0)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)   # -> zero
        self.assertEqual(self._renew(0, 42), MOTOR_ERR_INVALID_AUTHORIZATION)

    def test_base_update_preserves_deadline(self):
        # A base update within the configuration preserves the original authorization deadline.
        self._begin(0.1, 0.0)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)
        deadline = self._auth_deadline(0)
        self.assertEqual(self.h.lib.host_continuous_set_base(0.2, 0.0), MOTOR_OK)
        self.assertEqual(self._auth_deadline(0), deadline,
                         "base update must not restart or extend the authorization deadline")

    # ── D. tracking updates ───────────────────────────────────────────────

    def test_base_update_saturates_manual_down(self):
        # Base increase reduces capacity: the manual is re-saturated down, never restored.
        self._begin(0.1, 0.0)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)   # applied 0.1 (0.2 total)
        self.assertAlmostEqual(self._vel(0), 0.2, places=6)
        self.assertEqual(self.h.lib.host_continuous_set_base(0.2, 0.0), MOTOR_OK)
        # base 0.2 + manual re-saturated to 0.06 -> 0.26.
        self.assertAlmostEqual(self._vel(0), self._fine_ceiling(), places=6)

    def test_base_update_does_not_restore_saturated_component(self):
        # Base decrease increases capacity but does not restore the previously saturated manual.
        self._begin(0.2, 0.0)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)   # saturated to 0.06
        self.assertAlmostEqual(self._vel(0), self._fine_ceiling(), places=6)
        self.assertEqual(self.h.lib.host_continuous_set_base(0.0, 0.0), MOTOR_OK)
        # Manual stays at 0.06 (not restored to 0.1); effective = 0.06.
        self.assertAlmostEqual(self._vel(0), self._fine_ceiling() - 0.2, places=6)

    def test_base_update_saturates_manual_to_zero(self):
        # Base rises to the ceiling; the manual saturates to zero and its authorization is
        # invalidated.
        self._begin(0.1, 0.0)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)
        self.assertEqual(self.h.lib.host_continuous_set_base(self._fine_ceiling(), 0.0), MOTOR_OK)
        self.assertEqual(self._active(0), 0, "manual cancelled by base rise to the ceiling")
        self.assertEqual(self._auth_id(0), 0, "authorization invalidated")

    def test_set_base_rejects_base_exceeding_ceiling(self):
        # The low-level base setter rejects a base exceeding the active ceiling; promotion is a
        # higher-level TRACKING concern handled in motors_tracking_start (CP4), not here.
        self._begin(0.0, 0.0)
        self.assertEqual(self.h.lib.host_continuous_set_base(1.0, 0.0), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self.h.lib.host_continuous_config(), CONFIG_FINE)
        self.assertAlmostEqual(self._vel(0), 0.0, places=6, msg="base unchanged")

    # ── E. PulseGuide interaction ─────────────────────────────────────────

    def test_saturated_moveaxis_cancels_guide(self):
        # A saturated MoveAxis (base 0.15 + manual 0.2 -> 0.35 > 0.26) still cancels the active
        # same-axis guide (base 0.15 + guide 0.1 = 0.25 fits Fine).
        self._begin(0.15, 0.0)
        self.assertEqual(self.h.lib.host_motors_guide(0, 0.1, 1000), MOTOR_OK)
        self.assertEqual(self.h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, 0.2, 42), MOTOR_OK)   # saturated to ~0.11
        self.assertEqual(self.h.lib.host_guiding(), 0, "valid MoveAxis cancels the guide")

    def test_invalid_manual_preserves_guide(self):
        # A manual above the independent manual ceiling is rejected and preserves the guide.
        self._begin(0.0, 0.0)
        self.assertEqual(self.h.lib.host_motors_guide(0, 0.1, 1000), MOTOR_OK)
        self.assertEqual(self.h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, 3.0, 42), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self.h.lib.host_guiding(), 1, "guide preserved by rejected manual")

    def test_saturation_to_zero_preserves_other_axis_guide(self):
        # RA saturates to zero (RA base at the ceiling); a DEC timed correction is preserved
        # (saturation to zero does not cancel guides, CP0-R §6.5).
        self._begin(self._fine_ceiling(), 0.0)                    # RA base at the ceiling
        self.assertEqual(self.h.lib.host_motors_guide(1, 0.1, 1000), MOTOR_OK)  # DEC guide
        self.assertEqual(self.h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)   # RA -> zero
        self.assertEqual(self.h.lib.host_guiding(), 1, "DEC guide preserved by RA saturation to zero")
        self.assertEqual(self._auth_id(0), 0, "RA authorization invalidated")

    # ── F. safety and lifecycle ───────────────────────────────────────────

    def test_stop_clears_saturated_manual_and_auth(self):
        self._begin(0.2, 0.0)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)
        self.assertEqual(self.h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(self._auth_id(0), 0, "authorization cleared by STOP")
        self.assertEqual(self._active(0), 0, "manual cleared by STOP")

    def test_saturated_manual_limit_terminates_session(self):
        # A saturated Fine manual component is subject to the same limit termination as any
        # manual: an injected limit terminates the session with TERM_LIMIT and invalidates the
        # authorization — no resurrection of the saturated component, no stale authorization.
        self._begin(0.0, 0.0)
        self.assertEqual(self._authorize(0, 0.3, 42), MOTOR_OK)   # saturated to ~0.26
        self.assertEqual(self._active(0), 1, "saturated manual applied")
        self.h.lib.host_gen_force_limit_finish(0)   # inject a limit on the saturated RA
        self.h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(self.h.lib.host_termination_reason(), TERM_LIMIT,
                         "the injected limit must terminate the session")
        self.assertEqual(self._auth_id(0), 0, "authorization invalidated by the limit")
        self.assertEqual(self._active(0), 0, "saturated manual cleared")
        self.assertEqual(self.h.lib.host_has_hardware_fault(), 0,
                         "a limit is not a hardware fault")

    def test_saturation_preserves_config_mres_chopper(self):
        # Saturation never changes the configuration, MRES or driver mode.
        self._begin(0.2, 0.0)
        config = self.h.lib.host_continuous_config()
        mres = self.h.lib.host_microsteps_active()
        chop = self.h.lib.host_chop_mode()
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)
        self.assertEqual(self.h.lib.host_continuous_config(), config)
        self.assertEqual(self.h.lib.host_microsteps_active(), mres)
        self.assertEqual(self.h.lib.host_chop_mode(), chop)

    def test_default_guide_within_fine_under_saturation(self):
        # The default 0.25 guide still fits Fine combined with sidereal tracking after a manual
        # component is saturated and released.
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, 0.3, 42), MOTOR_OK)   # saturated manual
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)    # release manual
        self.assertEqual(self.h.lib.host_motors_guide(0, 0.25, 500), MOTOR_OK)
        self.assertEqual(self.h.lib.host_guiding(), 1)

    # ── R01 regression: rejected-operation ordering preserves authorizations ─

    def test_ra_saturation_to_zero_with_rejected_dec_preserves_auth(self):
        # Fine, RA base 0.1 + RA manual 0.1.  A TRACKING update that would saturate RA to zero
        # AND require DEC promotion is rejected whole; the RA authorization + deadline and the
        # RA manual/base are preserved.
        self._begin(0.1, 0.0)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)
        deadline = self._auth_deadline(0)
        self.assertEqual(self.h.lib.host_continuous_set_base(self._fine_ceiling(), 1.0),
                         MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._auth_id(0), 42, "RA authorization preserved")
        self.assertEqual(self._auth_deadline(0), deadline, "RA deadline preserved")
        self.assertEqual(self._active(0), 1, "RA manual preserved")
        self.assertAlmostEqual(self._vel(0), 0.2, places=6, msg="RA base+manual preserved")

    def test_dec_saturation_to_zero_with_rejected_ra_preserves_auth(self):
        # Symmetric: DEC saturates to zero, RA requires promotion; the whole request is rejected
        # and the DEC authorization + deadline are preserved.
        self._begin(0.0, 0.1)
        self.assertEqual(self._authorize(1, 0.1, 43), MOTOR_OK)
        deadline = self._auth_deadline(1)
        self.assertEqual(self.h.lib.host_continuous_set_base(1.0, self._fine_ceiling()),
                         MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._auth_id(1), 43, "DEC authorization preserved")
        self.assertEqual(self._auth_deadline(1), deadline, "DEC deadline preserved")
        self.assertEqual(self._active(1), 1, "DEC manual preserved")

    def test_rejected_due_to_timed_correction_preserves_guide(self):
        # A base update that would exceed the ceiling with an active timed correction is
        # rejected, preserving the timed correction.
        self._begin(0.0, 0.0)
        self.assertEqual(self.h.lib.host_motors_guide(0, 0.1, 1000), MOTOR_OK)
        self.assertEqual(self.h.lib.host_guiding(), 1)
        self.assertEqual(self.h.lib.host_continuous_set_base(0.2, 0.0), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self.h.lib.host_guiding(), 1, "timed correction preserved")

    def test_renewal_of_auth_preserved_by_rejection(self):
        # After a rejected base update, the preserved authorization can still be renewed.
        self._begin(0.1, 0.0)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)
        self.assertEqual(self.h.lib.host_continuous_set_base(self._fine_ceiling(), 1.0),
                         MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._renew(0, 42), MOTOR_OK, "renewal still succeeds after rejection")

    # ── R02 regression: floating-point saturation boundary ────────────────

    def test_saturation_boundary_sidereal_base(self):
        # The exact R02 reproduction: Fine, base 0.004178, manual 0.3 -> admitted (not rejected),
        # with the effective velocity inside the Fine ceiling in double precision.
        self._begin(0.004178, 0.0)
        self.assertEqual(self._authorize(0, 0.3, 42), MOTOR_OK)
        self.assertLessEqual(abs(self._vel(0)), self._fine_ceiling() + 1e-9)
        self.assertEqual(self._auth_id(0), 42, "authorization established")

    def test_saturation_boundary_bases_and_directions(self):
        # Positive and negative base magnitudes with same/opposite-direction requests: every
        # admissible request is saturated (not rejected) and the effective velocity stays inside
        # the ceiling when evaluated in double.
        for base in (0.004178, 0.05, 0.1, -0.004178, -0.05, -0.1):
            for req in (0.3, -0.3):
                self.h.reset()
                self._begin(base, 0.0)
                self.assertEqual(self._authorize(0, req, 42), MOTOR_OK,
                                 f"base={base} req={req} must be saturated, not rejected")
                self.assertLessEqual(abs(self._vel(0)), self._fine_ceiling() + 1e-9,
                                     f"base={base} req={req} effective within ceiling")

    def test_saturation_boundary_dec_bases_and_directions(self):
        # DEC mirror of the floating-point boundary: the R02 admissible-interval walk is
        # axis-independent, so a DEC base + manual pair must be saturated (not rejected) and the
        # effective DEC velocity must stay inside the Fine ceiling in double precision.
        for base in (0.004178, 0.05, 0.1, -0.004178, -0.05, -0.1):
            for req in (0.3, -0.3):
                self.h.reset()
                self._begin(0.0, base)
                self.assertEqual(self._authorize(1, req, 43), MOTOR_OK,
                                 f"DEC base={base} req={req} must be saturated, not rejected")
                self.assertLessEqual(abs(self._vel(1)), self._fine_ceiling() + 1e-9,
                                     f"DEC base={base} req={req} effective within ceiling")

    def test_saturation_boundary_dynamic(self):
        self._begin(2.0, 0.0)
        self.assertEqual(self._authorize(0, 1.0, 42), MOTOR_OK)
        self.assertLessEqual(abs(self._vel(0)), self._dynamic_ceiling() + 1e-9)

    def test_tracking_resaturation_boundary(self):
        # A TRACKING base update re-saturates the manual; the effective velocity stays within the
        # ceiling in double precision.
        self._begin(0.004178, 0.0)
        self.assertEqual(self._authorize(0, 0.3, 42), MOTOR_OK)   # saturated
        self.assertEqual(self.h.lib.host_continuous_set_base(0.1, 0.0), MOTOR_OK)
        self.assertLessEqual(abs(self._vel(0)), self._fine_ceiling() + 1e-9)


if __name__ == "__main__":
    unittest.main()
