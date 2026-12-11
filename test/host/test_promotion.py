"""Host tests — safe Fine-to-Dynamic promotion (MA09 CP4).

A TRACKING update whose base no longer fits Fine promotes the maintained session to Dynamic,
reusing the safe generator/driver reconfiguration path.  Manual composition pressure alone never
promotes; MoveAxis and PulseGuide never promote; an active timed correction blocks promotion
(D-MA09-03); Dynamic never downgrades.  The executed canonical position is preserved across the
transition.  These tests drive the production TRACKING entry point and assert the observable
configuration, MRES, chopper, velocity and position.
"""
import unittest

from harness import Harness, STATUS_TRACKING, STATUS_READY, SIDEREAL_DPS

MOTOR_OK = 0
MOTOR_ERR_OUT_OF_RANGE = 2
MOTOR_ERR_HARDWARE_ERROR = 4
MOTOR_ERR_BUSY = 6

CONFIG_FINE = 0
CONFIG_DYNAMIC = 1

TERM_LIMIT = 3


class PromotionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _tracking(self, ra, dec, op=1):
        return self.h.lib.host_tracking_start(ra, dec, op)

    def _config(self):
        return self.h.lib.host_continuous_config()

    def _authorize(self, axis, vel, auth):
        return self.h.lib.host_move_axis_authorize(axis, vel, auth)

    def _guide(self, axis, vel, duration):
        return self.h.lib.host_motors_guide(axis, vel, duration)

    def _assert_velocity(self, ra, dec):
        # The admitted applied velocities, read from the STATE snapshot, must equal the
        # requested base velocities (no manual/timed component is active in this sequence).
        self.assertAlmostEqual(self.h.lib.host_ra_velocity_dps(), ra, places=6)
        self.assertAlmostEqual(self.h.lib.host_dec_velocity_dps(), dec, places=6)

    def _assert_axis_moves(self, axis, positive, timeout=3.0):
        # The executed canonical position advances in the signed direction of the applied
        # velocity.  Polls until the net delta (from just after the update) has the expected
        # sign, so a brief in-flight pulse from the previous direction is absorbed rather than
        # mistaken for a stall.
        h = self.h
        getter = h.lib.host_ra_steps if axis == 0 else h.lib.host_dec_steps
        start = getter()
        direction = "positive" if positive else "negative"
        h.wait_until(
            lambda: (getter() - start) > 0 if positive else (getter() - start) < 0,
            timeout, f"axis {axis} continues moving {direction}")

    # ── A. promotion eligibility ──────────────────────────────────────────

    def test_fine_compatible_update_no_promotion(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)   # Fine
        self.assertEqual(self._tracking(0.1, 0.0), MOTOR_OK)            # still Fine
        self.assertEqual(self._config(), CONFIG_FINE)

    def test_positive_rate_promotion(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)

    def test_negative_rate_promotion(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._tracking(-1.0, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)

    def test_dec_only_promotion(self):
        self.assertEqual(self._tracking(0.0, SIDEREAL_DPS), MOTOR_OK)
        self.assertEqual(self._tracking(0.0, 1.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)

    def test_both_axes_promotion(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._tracking(1.0, -1.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)

    def test_exceeding_dynamic_rejected(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        v = self.h.lib.host_max_continuous_dps() + 0.5
        self.assertEqual(self._tracking(v, 0.0), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._config(), CONFIG_FINE, "Fine preserved on rejection")

    def test_moveaxis_never_promotes(self):
        # MoveAxis during Fine saturates (CP3) but never promotes.
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.3, 42), MOTOR_OK)   # saturated, no promotion
        self.assertEqual(self._config(), CONFIG_FINE)

    def test_pulseguide_never_promotes(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, 0.1, 500), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_FINE)

    # ── B. configuration application ──────────────────────────────────────

    def test_mres_transition_and_stealthchop(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.fine_mres())
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.dynamic_mres())
        self.assertEqual(self.h.lib.host_chop_mode(), 0, "StealthChop preserved")

    def test_no_downgrade(self):
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)          # Dynamic
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)  # stays Dynamic
        self.assertEqual(self._config(), CONFIG_DYNAMIC)

    def test_new_session_selects_fine_after_termination(self):
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)   # Dynamic
        self.assertEqual(self.h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(self.h.lib.host_status(), STATUS_READY)
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)   # new Fine session
        self.assertEqual(self._config(), CONFIG_FINE)

    def test_successive_two_axis_tracking_sequence(self):
        # The primary MA09 use case: continuous tracking through successive two-axis TRACKING
        # updates — start Fine, cross into Dynamic, continue with changing signed velocities,
        # return to Fine-compatible rates without a downgrade, then terminate normally.  The
        # session must stay continuous with exactly one Fine→Dynamic promotion and no
        # unnecessary reconfiguration, and the axes must keep executing (applied velocity +
        # signed canonical displacement) across every transition.
        h = self.h
        # 1. Start within Fine capacity (sidereal on both axes).
        self.assertEqual(self._tracking(SIDEREAL_DPS, SIDEREAL_DPS), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_FINE)
        self._assert_velocity(SIDEREAL_DPS, SIDEREAL_DPS)
        self._assert_axis_moves(0, True)
        self._assert_axis_moves(1, True)
        # 2. Cross into Dynamic capacity (both axes exceed the Fine ceiling).
        self.assertEqual(self._tracking(1.0, -0.5), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)
        self.assertEqual(h.lib.host_microsteps_active(), self.h.dynamic_mres(),
                         "Dynamic MRES applied on promotion")
        self._assert_velocity(1.0, -0.5)
        self._assert_axis_moves(0, True)    # RA continues + after promotion
        self._assert_axis_moves(1, False)   # DEC continues − after promotion
        # 3. Continue with changing signed velocities inside Dynamic (direction changes).
        self.assertEqual(self._tracking(2.0, 0.3), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)
        self._assert_velocity(2.0, 0.3)
        self._assert_axis_moves(0, True)
        self._assert_axis_moves(1, True)
        self.assertEqual(self._tracking(-1.5, 1.8), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)
        self._assert_velocity(-1.5, 1.8)
        self._assert_axis_moves(0, False)   # RA reverses to −
        self._assert_axis_moves(1, True)    # DEC continues +
        # 4. Return to Fine-compatible rates without an automatic downgrade.
        self.assertEqual(self._tracking(0.1, -0.1), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC, "no automatic Dynamic→Fine downgrade")
        self.assertEqual(h.lib.host_microsteps_active(), self.h.dynamic_mres(),
                         "Dynamic MRES retained (no downgrade reconfiguration)")
        self._assert_velocity(0.1, -0.1)
        self._assert_axis_moves(0, True)
        self._assert_axis_moves(1, False)
        # 5. Terminate normally through STOP.
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(self._config(), -1, "no session after STOP")

    # ── C. canonical executed position ────────────────────────────────────

    def test_canonical_position_not_reset_on_promotion(self):
        # Move to a nonzero position, then promote; the executed position must not reset.
        h = self.h
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        h.wait_until(lambda: h.lib.host_ra_steps() > 0, 2.0, "RA moves")
        ra_before = h.lib.host_ra_steps()
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)   # promote
        self.assertGreaterEqual(h.lib.host_ra_steps(), ra_before,
                                "canonical position must not reset on promotion")

    def test_both_axes_position_not_reset(self):
        h = self.h
        self.assertEqual(self._tracking(SIDEREAL_DPS, SIDEREAL_DPS), MOTOR_OK)
        h.wait_until(lambda: h.lib.host_ra_steps() > 0 and h.lib.host_dec_steps() > 0,
                     2.0, "both axes move")
        ra0, dec0 = h.lib.host_ra_steps(), h.lib.host_dec_steps()
        self.assertEqual(self._tracking(1.0, 1.0), MOTOR_OK)
        self.assertGreaterEqual(h.lib.host_ra_steps(), ra0, "RA position preserved")
        self.assertGreaterEqual(h.lib.host_dec_steps(), dec0, "DEC position preserved")

    # ── D. authorization lifecycle ────────────────────────────────────────

    def test_promotion_preserves_authorization(self):
        # Admit a saturated manual, then promote; the authorization id and deadline are preserved
        # and the manual is not restored.
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.3, 42), MOTOR_OK)   # saturated
        deadline = self.h.lib.host_move_axis_auth_deadline(0)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)      # promote
        self.assertEqual(self.h.lib.host_move_axis_auth_id(0), 42, "authorization preserved")
        self.assertEqual(self.h.lib.host_move_axis_auth_deadline(0), deadline,
                         "deadline preserved")

    def test_promotion_does_not_restore_saturated_manual(self):
        # The saturated manual magnitude is not restored just because Dynamic has more capacity.
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.3, 42), MOTOR_OK)   # saturated to ~0.256
        vel_before = self.h.lib.host_ra_velocity_dps()
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)      # promote
        # base 1.0 + preserved manual (not restored to 0.3).
        self.assertLess(self.h.lib.host_ra_velocity_dps(), 1.0 + 0.3,
                        "manual must not be restored to the requested magnitude")

    def test_renewal_after_promotion(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)      # promote
        self.assertEqual(self.h.lib.host_move_axis_renew(0, 42), MOTOR_OK,
                         "renewal succeeds after promotion")

    # ── E. active PulseGuide rejection (D-MA09-03) ────────────────────────

    def test_active_guide_blocks_promotion(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, 0.1, 1000), MOTOR_OK)
        self.assertEqual(self.h.lib.host_guiding(), 1)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._config(), CONFIG_FINE, "Fine preserved")
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.fine_mres(), "MRES preserved")
        self.assertEqual(self.h.lib.host_guiding(), 1, "guide preserved")

    def test_dec_guide_blocks_promotion(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(1, 0.1, 1000), MOTOR_OK)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._config(), CONFIG_FINE)

    def test_promotion_succeeds_after_guide_expiry(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, 0.1, 200), MOTOR_OK)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_ERR_OUT_OF_RANGE)  # blocked
        self.h.wait_not_guiding(timeout=5.0)
        # A new explicit TRACKING request now promotes.
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)

    # ── R01: authorization expiration during promotion ────────────────────

    def test_authorization_expired_before_promotion_removed(self):
        # Mark the authorization expired before the promotion (deterministic test-only deadline
        # injection), then promote; the promotion's transition-boundary expiry check removes the
        # manual and invalidates the authorization.  The same check (which reads the current time
        # at the boundary) also covers an authorization expiring during the transition.
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)
        self.h.lib.host_move_axis_expire_now(0)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)   # promote
        self.assertEqual(self.h.lib.host_move_axis_ra_active(), 0, "expired manual removed")
        self.assertEqual(self.h.lib.host_move_axis_auth_id(0), 0, "expired auth invalidated")
        self.assertAlmostEqual(self.h.lib.host_ra_velocity_dps(), 1.0, places=5,
                               msg="only the Dynamic base remains")

    def test_dec_authorization_expired_before_promotion_removed(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._authorize(1, 0.1, 43), MOTOR_OK)
        self.h.lib.host_move_axis_expire_now(1)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        self.assertEqual(self.h.lib.host_move_axis_dec_active(), 0, "expired DEC manual removed")
        self.assertEqual(self.h.lib.host_move_axis_auth_id(1), 0, "expired DEC auth invalidated")

    def test_one_axis_expiring_other_valid_during_promotion(self):
        # RA expires; DEC remains valid and is preserved independently.
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)
        self.assertEqual(self._authorize(1, 0.1, 43), MOTOR_OK)
        self.h.lib.host_move_axis_expire_now(0)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        self.assertEqual(self.h.lib.host_move_axis_ra_active(), 0, "RA manual removed")
        self.assertEqual(self.h.lib.host_move_axis_auth_id(0), 0, "RA auth invalidated")
        self.assertEqual(self.h.lib.host_move_axis_dec_active(), 1, "DEC manual preserved")
        self.assertEqual(self.h.lib.host_move_axis_auth_id(1), 43, "DEC auth preserved")

    def test_stale_renewal_after_expiration_rejected(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.1, 42), MOTOR_OK)
        self.h.lib.host_move_axis_expire_now(0)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)   # promote (expiry removes manual)
        self.assertEqual(self.h.lib.host_move_axis_renew(0, 42), 7,
                         "stale renewal rejected after expiration")

    # ── R02: exact canonical executed-position accounting ─────────────────

    def test_no_position_rescaling_on_promotion(self):
        # The canonical position is not rescaled across the MRES change (256/128 -> 256/16).
        h = self.h
        h.lib.host_set_ra_steps(1000)
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        ra = h.lib.host_ra_steps()
        self.assertGreaterEqual(ra, 1000, "no position reset")
        self.assertLess(ra, 1000 + 256, "no large rescale (only a few Dynamic quanta)")

    def test_position_not_aligned_to_dynamic_boundary_preserved(self):
        # A position not aligned to a Dynamic microstep boundary stays on the same residue
        # class (it is never rounded to the boundary or rescaled).
        h = self.h
        h.lib.host_set_ra_steps(1001)
        quantum = self.h.canonical_microsteps() // self.h.dynamic_mres()
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        ra = h.lib.host_ra_steps()
        self.assertGreaterEqual(ra, 1001, "no position reset")
        self.assertEqual(ra % quantum, 1001 % quantum,
                         "position preserved modulo the Dynamic quantum")

    # ── R03: transition safety / failure ──────────────────────────────────

    def test_fault_blocks_promotion(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self.h.lib.host_enter_hardware_fault(), 1)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_ERR_HARDWARE_ERROR)
        self.assertEqual(self.h.lib.host_continuous_config(), -1, "no session after fault")

    def test_promotion_does_not_erase_pending_limit(self):
        # A pending LIMIT termination is never erased by the promotion's stop.  On MRES-changing
        # profiles (H300/BFT) the limit-preserving stop defers the promotion (BUSY); on same-MRES
        # Monturita the hot velocity update is a no-op over the limited axis (OK).  Either way the
        # session terminates with the LIMIT reason.
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        rc = self.h.lib.host_force_limit_and_promote(0)   # atomic limit injection + promotion
        self.assertIn(rc, (MOTOR_OK, MOTOR_ERR_BUSY))
        self.h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(self.h.lib.host_termination_reason(), TERM_LIMIT,
                         "LIMIT termination preserved")

    def test_promotion_does_not_erase_pending_dec_limit(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        rc = self.h.lib.host_force_limit_and_promote(1)   # atomic DEC limit injection + promotion
        self.assertIn(rc, (MOTOR_OK, MOTOR_ERR_BUSY))
        self.h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(self.h.lib.host_termination_reason(), TERM_LIMIT,
                         "DEC LIMIT termination preserved")

    # ── R05: strengthened promotion assertions ────────────────────────────

    def test_promotion_preserves_exact_saturated_manual(self):
        # A saturated manual component preserves its exact applied magnitude across promotion
        # (neither restored to the request nor discarded).
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.3, 42), MOTOR_OK)   # saturated to ceiling - base
        saturated = self.h.fine_max_dps() - SIDEREAL_DPS
        self.assertAlmostEqual(self.h.lib.host_ra_velocity_dps(), SIDEREAL_DPS + saturated,
                               places=5, msg="saturated manual applied before promotion")
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)      # promote
        self.assertAlmostEqual(self.h.lib.host_ra_velocity_dps(), 1.0 + saturated, places=5,
                               msg="manual magnitude preserved across promotion")

    def test_guide_blocked_promotion_preserves_base_velocity(self):
        # A guide-blocked promotion preserves the admitted effective velocity (base + guide)
        # and the active guide, with no reconfiguration.
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, 0.1, 1000), MOTOR_OK)
        before = self.h.lib.host_ra_velocity_dps()   # base + guide
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_ERR_OUT_OF_RANGE)
        self.assertAlmostEqual(self.h.lib.host_ra_velocity_dps(), before, places=5,
                               msg="effective velocity (base + guide) preserved on rejection")
        self.assertEqual(self.h.lib.host_guiding(), 1, "guide preserved")
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.fine_mres(),
                         "MRES preserved (no reconfiguration)")

    def test_no_automatic_promotion_after_guide_expiry(self):
        # After a blocked promotion, no automatic promotion occurs before an explicit request.
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._guide(0, 0.1, 200), MOTOR_OK)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_ERR_OUT_OF_RANGE)  # blocked
        self.h.wait_not_guiding(timeout=5.0)
        self.assertEqual(self._config(), CONFIG_FINE, "no automatic promotion after expiry")


if __name__ == "__main__":
    unittest.main()
