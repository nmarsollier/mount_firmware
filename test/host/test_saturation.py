"""Host tests — manual admission, promotion and saturation (MA10 + configuration transition).

The applied manual component is `M_applied = clamp(M_requested, -L - B, L - B)`, where B is the
admitted base tracking velocity and L the admission configuration ceiling; the effective velocity is
`B + M_applied`.  A manual request that no longer fits the Fine configuration promotes the session to
High (saturating at the High ceiling, never rejecting a finite request); only non-finite values are
rejected.  Base updates keep the tracking configuration's ceiling and never promote: a base rise that
exhausts the remaining manual capacity saturates the manual to zero and invalidates its authorization.
Renewal preserves the applied component and never restores an earlier value.

These tests drive the production motors entry points and derive their inputs from the actual
effective Fine/High capabilities of the selected profile.
"""
import unittest

from harness import Harness, STATUS_TRACKING, STATUS_READY, SIDEREAL_DPS, CHOP_HYBRID

MOTOR_OK = 0
MOTOR_ERR_OUT_OF_RANGE = 2
MOTOR_ERR_INVALID_AUTHORIZATION = 7

CONFIG_FINE = 0
CONFIG_HIGH = 1

TERM_LIMIT = 3


class SaturationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _fine_ceiling(self):
        return self.h.fine_max_velocity_dps()

    def _high_ceiling(self):
        return self.h.high_max_velocity_dps()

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

    def _wait_config(self, config, timeout=5.0):
        self.h.wait_until(lambda: self.h.lib.host_continuous_config() == config,
                          timeout, f"config={config}")

    # ── A. manual admission, promotion and saturation ───────────────────────

    def test_within_capacity_no_saturation(self):
        # Fine, base 0.1·L, manual 0.1·L -> 0.2·L <= L: applied unchanged.
        L = self._fine_ceiling()
        self._begin(0.1 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.1 * L, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), 0.2 * L, places=6)

    def test_partial_saturation_promotes(self):
        # Fine, base 0.8·L, manual 0.4·L -> 1.2·L > L: the session promotes to High (no
        # saturation — 1.2·L is well within the High ceiling).
        L = self._fine_ceiling()
        self._begin(0.8 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.4 * L, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), 1.2 * L, places=6)
        self._wait_config(CONFIG_HIGH)

    def test_negative_partial_saturation_promotes(self):
        # Fine, base -0.8·L, manual -0.4·L -> -1.2·L: promotes to High, preserving direction.
        L = self._fine_ceiling()
        self._begin(-0.8 * L, 0.0)
        self.assertEqual(self._authorize(0, -0.4 * L, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), -1.2 * L, places=6)
        self._wait_config(CONFIG_HIGH)

    def test_exact_boundary_no_saturation(self):
        # Fine, base 0.0, manual exactly at the ceiling: applied unchanged.
        L = self._fine_ceiling()
        self._begin(0.0, 0.0)
        self.assertEqual(self._authorize(0, L, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), L, places=6)

    def test_high_selection_admits_above_fine(self):
        # A standalone MoveAxis above the Fine ceiling selects High and is admitted.
        self.assertEqual(self._authorize(0, self._fine_ceiling() * 1.5, 42), MOTOR_OK)
        self.assertEqual(self.h.lib.host_continuous_config(), CONFIG_HIGH)
        self.assertLessEqual(abs(self._vel(0)), self._high_ceiling() + 1e-9)

    def test_above_high_ceiling_saturated(self):
        # A request above the High ceiling is saturated (admitted), never rejected.
        self._begin(0.0, 0.0)
        above = self._high_ceiling() * 2.0
        self.assertEqual(self._authorize(0, above, 42), MOTOR_OK)
        self.assertEqual(self._auth_id(0), 42, "authorization established")
        self.assertLessEqual(abs(self._vel(0)), self._high_ceiling() + 1e-9)
        self._wait_config(CONFIG_HIGH)

    def test_nonfinite_rejected(self):
        self._begin(0.0, 0.0)
        self.assertEqual(self._authorize(0, float("nan"), 42), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._authorize(0, float("inf"), 42), MOTOR_ERR_OUT_OF_RANGE)

    def test_both_axes_independently(self):
        # Fine, RA manual 2·L promotes to High; DEC base 0.1·L + manual 0.1·L is applied.
        L = self._fine_ceiling()
        self._begin(0.0, 0.1 * L)
        self.assertEqual(self._authorize(0, 2.0 * L, 42), MOTOR_OK)   # RA promotes
        self.assertEqual(self._authorize(1, 0.1 * L, 43), MOTOR_OK)   # DEC 0.2·L
        self.assertAlmostEqual(self._vel(0), 2.0 * L, places=6)
        self.assertAlmostEqual(self._vel(1), 0.2 * L, places=6)
        self.assertEqual(self._auth_id(0), 42)
        self.assertEqual(self._auth_id(1), 43)

    # ── B. promotion at the Fine ceiling (no more manual saturation to zero) ─

    def test_positive_manual_at_ceiling_promotes(self):
        # Fine, base at the positive ceiling, positive manual -> promotes to High (the manual is
        # applied, not saturated to zero).
        L = self._fine_ceiling()
        self._begin(L, 0.0)
        self.assertEqual(self._authorize(0, 0.1 * L, 42), MOTOR_OK)
        self.assertEqual(self._active(0), 1, "manual component applied (promoted)")
        self.assertEqual(self._auth_id(0), 42, "authorization established")
        self.assertAlmostEqual(self._vel(0), 1.1 * L, places=6)

    def test_negative_manual_at_ceiling_promotes(self):
        # Fine, base at the negative ceiling, negative manual -> promotes to High.
        L = self._fine_ceiling()
        self._begin(-L, 0.0)
        self.assertEqual(self._authorize(0, -0.1 * L, 42), MOTOR_OK)
        self.assertEqual(self._active(0), 1, "manual component applied (promoted)")
        self.assertEqual(self._auth_id(0), 42, "authorization established")
        self.assertAlmostEqual(self._vel(0), -1.1 * L, places=6)

    def test_promotion_preserves_other_axis(self):
        # RA base at the Fine ceiling; a DEC manual is applied (within Fine), then an RA manual
        # promotes to High; both authorizations are preserved.
        L = self._fine_ceiling()
        self._begin(L, 0.0)
        self.assertEqual(self._authorize(1, 0.1 * L, 43), MOTOR_OK)   # DEC 0.1·L
        self.assertEqual(self._authorize(0, 0.1 * L, 42), MOTOR_OK)   # RA -> promotes
        self.assertEqual(self._auth_id(0), 42, "RA authorization established")
        self.assertEqual(self._auth_id(1), 43, "DEC authorization preserved")

    # ── C. renewable authorization ────────────────────────────────────────

    def test_promoting_movement_establishes_authorization(self):
        L = self._fine_ceiling()
        self._begin(0.8 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.4 * L, 42), MOTOR_OK)   # promotes
        self.assertEqual(self._auth_id(0), 42, "authorization established for the promoted movement")

    def test_renewal_preserves_promoted_component(self):
        # Renewal extends the deadline but never re-applies an earlier velocity.
        L = self._fine_ceiling()
        self._begin(0.8 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.4 * L, 42), MOTOR_OK)   # promotes
        before = self._vel(0)
        self.assertEqual(self._renew(0, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), before, places=6,
                               msg="renewal does not restore an earlier velocity")
        self.assertEqual(self._auth_id(0), 42)

    def test_promotion_then_renewal_accepted(self):
        # Promotion keeps the authorization: renewal succeeds (no saturation-to-zero).
        L = self._fine_ceiling()
        self._begin(L, 0.0)
        self.assertEqual(self._authorize(0, 0.1 * L, 42), MOTOR_OK)   # promotes
        self.assertEqual(self._renew(0, 42), MOTOR_OK)

    def test_base_update_preserves_deadline(self):
        # A base update within the configuration preserves the original authorization deadline.
        L = self._fine_ceiling()
        self._begin(0.1 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.1 * L, 42), MOTOR_OK)
        deadline = self._auth_deadline(0)
        self.assertEqual(self.h.lib.host_continuous_set_base(0.2 * L, 0.0), MOTOR_OK)
        self.assertEqual(self._auth_deadline(0), deadline,
                         "base update must not restart or extend the authorization deadline")

    # ── D. tracking updates ───────────────────────────────────────────────

    def test_base_update_saturates_manual_down(self):
        # Base increase reduces the Fine capacity: the manual is re-saturated down, never restored.
        L = self._fine_ceiling()
        self._begin(0.1 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.4 * L, 42), MOTOR_OK)   # applied 0.4·L (0.5·L total)
        self.assertAlmostEqual(self._vel(0), 0.5 * L, places=6)
        self.assertEqual(self.h.lib.host_continuous_set_base(0.8 * L, 0.0), MOTOR_OK)
        # base 0.8·L + manual re-saturated to 0.2·L -> L.
        self.assertAlmostEqual(self._vel(0), L, places=6)

    def test_base_update_does_not_restore_promoted_component(self):
        # Base decrease after a promotion does not re-saturate the manual below its requested value.
        L = self._fine_ceiling()
        self._begin(0.8 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.4 * L, 42), MOTOR_OK)   # promotes
        self.assertAlmostEqual(self._vel(0), 1.2 * L, places=6)
        self.assertEqual(self.h.lib.host_continuous_set_base(0.0, 0.0), MOTOR_OK)
        # Manual stays at 0.4·L; effective = 0.4·L.
        self.assertAlmostEqual(self._vel(0), 0.4 * L, places=6)

    def test_base_update_saturates_manual_to_zero(self):
        # Base rises to the Fine ceiling; the manual saturates to zero and its authorization is
        # invalidated (base updates never promote).
        L = self._fine_ceiling()
        self._begin(0.1 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.1 * L, 42), MOTOR_OK)
        self.assertEqual(self.h.lib.host_continuous_set_base(L, 0.0), MOTOR_OK)
        self.assertEqual(self._active(0), 0, "manual cancelled by base rise to the ceiling")
        self.assertEqual(self._auth_id(0), 0, "authorization invalidated")

    def test_set_base_saturates_base_exceeding_ceiling(self):
        # The base is saturated to the tracking ceiling (never rejected, never promoted).
        self._begin(0.0, 0.0)
        above = self._high_ceiling() * 2.0
        self.assertEqual(self.h.lib.host_continuous_set_base(above, 0.0), MOTOR_OK)
        self.assertEqual(self.h.lib.host_continuous_config(), CONFIG_FINE)
        self.assertLessEqual(abs(self._vel(0)), self._fine_ceiling() + 1e-9)

    # ── E. PulseGuide interaction ─────────────────────────────────────────

    def test_promoting_moveaxis_cancels_guide(self):
        # A promoting MoveAxis still cancels the active same-axis guide.
        L = self._fine_ceiling()
        self._begin(0.15 * L, 0.0)
        self.assertEqual(self.h.lib.host_motors_guide(0, 0.1 * L, 1000), MOTOR_OK)
        self.assertEqual(self.h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, 0.9 * L, 42), MOTOR_OK)   # promotes
        self.assertEqual(self.h.lib.host_guiding(), 0, "valid MoveAxis cancels the guide")

    def test_nonfinite_manual_preserves_guide(self):
        # A non-finite manual is rejected and preserves the guide.
        self._begin(0.0, 0.0)
        self.assertEqual(self.h.lib.host_motors_guide(0, 0.1, 1000), MOTOR_OK)
        self.assertEqual(self.h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, float("nan"), 42), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self.h.lib.host_guiding(), 1, "guide preserved by rejected manual")

    def test_promotion_cancels_other_axis_guide(self):
        # A promotion cancels the timed corrections on both axes (the manual/guide exclusion).
        L = self._fine_ceiling()
        self._begin(L, 0.0)
        self.assertEqual(self.h.lib.host_motors_guide(1, 0.1, 1000), MOTOR_OK)  # DEC guide
        self.assertEqual(self.h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, 0.1 * L, 42), MOTOR_OK)   # RA -> promotes
        self.assertEqual(self.h.lib.host_guiding(), 0, "promotion cancels the DEC guide")
        self.assertEqual(self._auth_id(0), 42, "RA authorization established")

    # ── F. safety and lifecycle ───────────────────────────────────────────

    def test_stop_clears_saturated_manual_and_auth(self):
        L = self._fine_ceiling()
        self._begin(0.8 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.4 * L, 42), MOTOR_OK)
        self.assertEqual(self.h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(self._auth_id(0), 0, "authorization cleared by STOP")
        self.assertEqual(self._active(0), 0, "manual cleared by STOP")

    def test_saturated_manual_limit_terminates_session(self):
        L = self._fine_ceiling()
        self._begin(0.0, 0.0)
        self.assertEqual(self._authorize(0, 0.5 * L, 42), MOTOR_OK)   # within Fine
        self.assertEqual(self._active(0), 1, "manual applied")
        self.h.lib.host_gen_force_limit_finish(0)   # inject a limit on the RA
        self.h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(self.h.lib.host_termination_reason(), TERM_LIMIT,
                         "the injected limit must terminate the session")
        self.assertEqual(self._auth_id(0), 0, "authorization invalidated by the limit")
        self.assertEqual(self._active(0), 0, "manual cleared")
        self.assertEqual(self.h.lib.host_has_hardware_fault(), 0,
                         "a limit is not a hardware fault")

    def test_promotion_changes_config_mres_chopper(self):
        # A promotion changes the configuration, MRES and driver mode (Fine -> High).
        L = self._fine_ceiling()
        self._begin(0.8 * L, 0.0)
        self.assertEqual(self.h.lib.host_continuous_config(), CONFIG_FINE)
        self.assertEqual(self._authorize(0, 0.4 * L, 42), MOTOR_OK)   # promotes
        self._wait_config(CONFIG_HIGH)
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.high_mres())
        self.assertEqual(self.h.lib.host_chop_mode(), CHOP_HYBRID)

    def test_default_guide_within_fine_under_promotion_release(self):
        # A default 0.25 guide still fits Fine combined with sidereal tracking after a manual
        # component is promoted and released (restoration returns to Fine).
        L = self._fine_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, 0.5 * L, 42), MOTOR_OK)   # within Fine (0.5·L)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)        # release manual
        self.assertEqual(self.h.lib.host_motors_guide(0, 0.25, 500), MOTOR_OK)
        self.assertEqual(self.h.lib.host_guiding(), 1)

    # ── R02 regression: floating-point admission boundary ────────────────

    def test_saturation_boundary_sidereal_base(self):
        # Fine, base 0.004178, manual 0.5·L -> admitted (not rejected), inside the Fine ceiling.
        L = self._fine_ceiling()
        self._begin(0.004178, 0.0)
        self.assertEqual(self._authorize(0, 0.5 * L, 42), MOTOR_OK)
        self.assertLessEqual(abs(self._vel(0)), L + 1e-9)
        self.assertEqual(self._auth_id(0), 42, "authorization established")

    def test_saturation_boundary_bases_and_directions(self):
        # Positive and negative base magnitudes with same/opposite-direction requests: every
        # admissible request is accepted and the composed velocity (base + manual) is preserved
        # exactly — within Fine unchanged, beyond Fine promoted to High (never saturated down).
        L = self._fine_ceiling()
        for base in (0.004178, 0.1 * L, 0.3 * L, -0.004178, -0.1 * L, -0.3 * L):
            for req in (0.9 * L, -0.9 * L):
                self.h.reset()
                self._begin(base, 0.0)
                self.assertEqual(self._authorize(0, req, 42), MOTOR_OK,
                                 f"base={base} req={req} must be admitted")
                self.assertAlmostEqual(self._vel(0), base + req, places=6,
                                       msg=f"base={base} req={req} composed velocity preserved")


if __name__ == "__main__":
    unittest.main()
