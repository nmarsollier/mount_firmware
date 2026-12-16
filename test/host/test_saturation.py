"""Host tests — manual velocity saturation (MA10).

The applied manual component is `M_applied = clamp(M_requested, -L - B, L - B)`, where B is the
admitted base tracking velocity and L the active configuration ceiling; the effective velocity is
`B + M_applied`.  A valid velocity above the active ceiling is saturated (never rejected); only
non-finite values are rejected.  A nonzero request that saturates to zero cancels its axis's manual
component and invalidates its authorization.  Renewal preserves the applied (saturated) component and
never restores an earlier unsaturated value.

These tests drive the production motors entry points and derive their inputs from the actual
effective Fine/High capabilities of the selected profile.
"""
import unittest

from harness import Harness, STATUS_TRACKING, STATUS_READY, SIDEREAL_DPS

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

    # ── A. manual admission and saturation ────────────────────────────────

    def test_within_capacity_no_saturation(self):
        # Fine, base 0.1·L, manual 0.1·L -> 0.2·L <= L: applied unchanged.
        L = self._fine_ceiling()
        self._begin(0.1 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.1 * L, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), 0.2 * L, places=6)

    def test_partial_saturation(self):
        # Fine, base 0.8·L, manual 0.4·L -> 1.2·L > L: saturated to 0.2·L.
        L = self._fine_ceiling()
        self._begin(0.8 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.4 * L, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), L, places=6)

    def test_negative_partial_saturation(self):
        # Fine, base -0.8·L, manual -0.4·L -> -1.2·L < -L: saturated to -0.2·L.
        L = self._fine_ceiling()
        self._begin(-0.8 * L, 0.0)
        self.assertEqual(self._authorize(0, -0.4 * L, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), -L, places=6)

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

    def test_nonfinite_rejected(self):
        self._begin(0.0, 0.0)
        self.assertEqual(self._authorize(0, float("nan"), 42), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._authorize(0, float("inf"), 42), MOTOR_ERR_OUT_OF_RANGE)

    def test_both_axes_independently(self):
        # Fine, RA base 0.0 (manual saturated), DEC base 0.1·L (manual within capacity).
        L = self._fine_ceiling()
        self._begin(0.0, 0.1 * L)
        self.assertEqual(self._authorize(0, 2.0 * L, 42), MOTOR_OK)   # RA saturated to L
        self.assertEqual(self._authorize(1, 0.1 * L, 43), MOTOR_OK)   # DEC 0.2·L
        self.assertAlmostEqual(self._vel(0), L, places=6)
        self.assertAlmostEqual(self._vel(1), 0.2 * L, places=6)
        self.assertEqual(self._auth_id(0), 42)
        self.assertEqual(self._auth_id(1), 43)

    # ── B. saturation to zero ─────────────────────────────────────────────

    def test_positive_saturation_to_zero(self):
        # Fine, base at the positive ceiling, positive manual -> saturates to zero.
        L = self._fine_ceiling()
        self._begin(L, 0.0)
        self.assertEqual(self._authorize(0, 0.1 * L, 42), MOTOR_OK)
        self.assertEqual(self._active(0), 0, "manual component cancelled")
        self.assertEqual(self._auth_id(0), 0, "authorization invalidated")
        self.assertAlmostEqual(self._vel(0), L, places=6, msg="base preserved at the ceiling")

    def test_negative_saturation_to_zero(self):
        # Fine, base at the negative ceiling, negative manual -> saturates to zero.
        L = self._fine_ceiling()
        self._begin(-L, 0.0)
        self.assertEqual(self._authorize(0, -0.1 * L, 42), MOTOR_OK)
        self.assertEqual(self._active(0), 0, "manual component cancelled")
        self.assertEqual(self._auth_id(0), 0, "authorization invalidated")
        self.assertAlmostEqual(self._vel(0), -L, places=6)

    def test_saturation_to_zero_preserves_other_axis(self):
        # RA saturates to zero; DEC manual + authorization are preserved.
        L = self._fine_ceiling()
        self._begin(L, 0.0)
        self.assertEqual(self._authorize(1, 0.1 * L, 43), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.1 * L, 42), MOTOR_OK)   # RA -> zero
        self.assertEqual(self._auth_id(0), 0, "RA authorization invalidated")
        self.assertEqual(self._auth_id(1), 43, "DEC authorization preserved")

    # ── C. renewable authorization ────────────────────────────────────────

    def test_saturated_movement_establishes_authorization(self):
        L = self._fine_ceiling()
        self._begin(0.8 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.4 * L, 42), MOTOR_OK)   # saturated
        self.assertEqual(self._auth_id(0), 42, "authorization established for the saturated movement")

    def test_renewal_preserves_saturated_component(self):
        # Renewal extends the deadline but never re-applies the unsaturated requested velocity.
        L = self._fine_ceiling()
        self._begin(0.8 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.4 * L, 42), MOTOR_OK)   # saturated to 0.2·L
        before = self._vel(0)
        self.assertEqual(self._renew(0, 42), MOTOR_OK)
        self.assertAlmostEqual(self._vel(0), before, places=6,
                               msg="renewal does not restore the unsaturated velocity")
        self.assertEqual(self._auth_id(0), 42)

    def test_saturation_to_zero_then_renewal_rejected(self):
        # After saturation to zero the authorization is gone; renewal is rejected.
        L = self._fine_ceiling()
        self._begin(L, 0.0)
        self.assertEqual(self._authorize(0, 0.1 * L, 42), MOTOR_OK)   # -> zero
        self.assertEqual(self._renew(0, 42), MOTOR_ERR_INVALID_AUTHORIZATION)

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
        # Base increase reduces capacity: the manual is re-saturated down, never restored.
        L = self._fine_ceiling()
        self._begin(0.1 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.4 * L, 42), MOTOR_OK)   # applied 0.4·L (0.5·L total)
        self.assertAlmostEqual(self._vel(0), 0.5 * L, places=6)
        self.assertEqual(self.h.lib.host_continuous_set_base(0.8 * L, 0.0), MOTOR_OK)
        # base 0.8·L + manual re-saturated to 0.2·L -> L.
        self.assertAlmostEqual(self._vel(0), L, places=6)

    def test_base_update_does_not_restore_saturated_component(self):
        # Base decrease increases capacity but does not restore the previously saturated manual.
        L = self._fine_ceiling()
        self._begin(0.8 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.4 * L, 42), MOTOR_OK)   # saturated to 0.2·L
        self.assertAlmostEqual(self._vel(0), L, places=6)
        self.assertEqual(self.h.lib.host_continuous_set_base(0.0, 0.0), MOTOR_OK)
        # Manual stays at 0.2·L (not restored to 0.4·L); effective = 0.2·L.
        self.assertAlmostEqual(self._vel(0), 0.2 * L, places=6)

    def test_base_update_saturates_manual_to_zero(self):
        # Base rises to the ceiling; the manual saturates to zero and its authorization is
        # invalidated.
        L = self._fine_ceiling()
        self._begin(0.1 * L, 0.0)
        self.assertEqual(self._authorize(0, 0.1 * L, 42), MOTOR_OK)
        self.assertEqual(self.h.lib.host_continuous_set_base(L, 0.0), MOTOR_OK)
        self.assertEqual(self._active(0), 0, "manual cancelled by base rise to the ceiling")
        self.assertEqual(self._auth_id(0), 0, "authorization invalidated")

    def test_set_base_saturates_base_exceeding_ceiling(self):
        # The base is saturated to the active ceiling (never rejected); the configuration is
        # immutable.
        self._begin(0.0, 0.0)
        above = self._high_ceiling() * 2.0
        self.assertEqual(self.h.lib.host_continuous_set_base(above, 0.0), MOTOR_OK)
        self.assertEqual(self.h.lib.host_continuous_config(), CONFIG_FINE)
        self.assertLessEqual(abs(self._vel(0)), self._fine_ceiling() + 1e-9)

    # ── E. PulseGuide interaction ─────────────────────────────────────────

    def test_saturated_moveaxis_cancels_guide(self):
        # A saturated MoveAxis still cancels the active same-axis guide.
        L = self._fine_ceiling()
        self._begin(0.15 * L, 0.0)
        self.assertEqual(self.h.lib.host_motors_guide(0, 0.1 * L, 1000), MOTOR_OK)
        self.assertEqual(self.h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, 0.9 * L, 42), MOTOR_OK)   # saturated
        self.assertEqual(self.h.lib.host_guiding(), 0, "valid MoveAxis cancels the guide")

    def test_nonfinite_manual_preserves_guide(self):
        # A non-finite manual is rejected and preserves the guide.
        self._begin(0.0, 0.0)
        self.assertEqual(self.h.lib.host_motors_guide(0, 0.1, 1000), MOTOR_OK)
        self.assertEqual(self.h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, float("nan"), 42), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self.h.lib.host_guiding(), 1, "guide preserved by rejected manual")

    def test_saturation_to_zero_preserves_other_axis_guide(self):
        # RA saturates to zero (RA base at the ceiling); a DEC timed correction is preserved.
        L = self._fine_ceiling()
        self._begin(L, 0.0)                                          # RA base at the ceiling
        self.assertEqual(self.h.lib.host_motors_guide(1, 0.1, 1000), MOTOR_OK)  # DEC guide
        self.assertEqual(self.h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, 0.1 * L, 42), MOTOR_OK)   # RA -> zero
        self.assertEqual(self.h.lib.host_guiding(), 1, "DEC guide preserved by RA saturation to zero")
        self.assertEqual(self._auth_id(0), 0, "RA authorization invalidated")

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
        self.assertEqual(self._authorize(0, 0.5 * L, 42), MOTOR_OK)   # saturated to L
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
        L = self._fine_ceiling()
        self._begin(0.8 * L, 0.0)
        config = self.h.lib.host_continuous_config()
        mres = self.h.lib.host_microsteps_active()
        chop = self.h.lib.host_chop_mode()
        self.assertEqual(self._authorize(0, 0.4 * L, 42), MOTOR_OK)
        self.assertEqual(self.h.lib.host_continuous_config(), config)
        self.assertEqual(self.h.lib.host_microsteps_active(), mres)
        self.assertEqual(self.h.lib.host_chop_mode(), chop)

    def test_default_guide_within_fine_under_saturation(self):
        # A default 0.25 guide still fits Fine combined with sidereal tracking after a manual
        # component is saturated and released.
        L = self._fine_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, 0.5 * L, 42), MOTOR_OK)   # saturated manual
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)        # release manual
        self.assertEqual(self.h.lib.host_motors_guide(0, 0.25, 500), MOTOR_OK)
        self.assertEqual(self.h.lib.host_guiding(), 1)

    # ── R02 regression: floating-point saturation boundary ────────────────

    def test_saturation_boundary_sidereal_base(self):
        # Fine, base 0.004178, manual 0.5·L -> saturated (not rejected), inside the Fine ceiling.
        L = self._fine_ceiling()
        self._begin(0.004178, 0.0)
        self.assertEqual(self._authorize(0, 0.5 * L, 42), MOTOR_OK)
        self.assertLessEqual(abs(self._vel(0)), L + 1e-9)
        self.assertEqual(self._auth_id(0), 42, "authorization established")

    def test_saturation_boundary_bases_and_directions(self):
        # Positive and negative base magnitudes with same/opposite-direction requests: every
        # admissible request is saturated (not rejected) and the effective velocity stays inside
        # the ceiling in double precision.
        L = self._fine_ceiling()
        for base in (0.004178, 0.1 * L, 0.3 * L, -0.004178, -0.1 * L, -0.3 * L):
            for req in (0.9 * L, -0.9 * L):
                self.h.reset()
                self._begin(base, 0.0)
                self.assertEqual(self._authorize(0, req, 42), MOTOR_OK,
                                 f"base={base} req={req} must be saturated, not rejected")
                self.assertLessEqual(abs(self._vel(0)), L + 1e-9,
                                     f"base={base} req={req} effective within ceiling")


if __name__ == "__main__":
    unittest.main()
