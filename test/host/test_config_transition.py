"""Host tests — Fine/High configuration transition (MA10 evolution).

A MoveAxis that no longer fits the Fine configuration promotes the session to High (saturated at the
High ceiling); once High, subsequent manual updates stay High regardless of velocity.  When the last
manual motion ends on a maintained session that was temporarily promoted from Fine, the preceding
tracking configuration is restored.  A configuration switch always decelerates to confirmed rest,
applies MRES/chopper at rest, then re-publishes the preserved base + manual components.  STOP, PARK,
LIMIT, FAULT and power loss cancel any pending transition.  The active (telemetry) configuration is
the verified physical configuration, never the pending target.

These tests drive the production entry points and derive inputs from the actual Fine/High
capabilities of the selected profile.
"""
import unittest

from harness import Harness, STATUS_READY, STATUS_TRACKING, SIDEREAL_DPS

MOTOR_OK = 0
MOTOR_ERR_NOT_READY = 3

CONFIG_FINE = 0
CONFIG_HIGH = 1

PENDING_NONE = -1
PENDING_FINE = 0
PENDING_HIGH = 1

TERM_LIMIT = 3


class ConfigTransitionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _fine_ceiling(self):
        return self.h.fine_max_velocity_dps()

    def _high_ceiling(self):
        return self.h.high_max_velocity_dps()

    def _promote_velocity(self):
        """A manual/base velocity strictly between the Fine and High ceilings.

        Used wherever a MoveAxis must exceed the Fine ceiling to promote the session to High.
        ``self._promote_velocity()`` is no longer guaranteed above Fine now that High is capped near Fine
        (BFT: High/Fine ≈ 1.875), so the midpoint is used instead.
        """
        return (self._fine_ceiling() + self._high_ceiling()) / 2.0

    def _begin(self, base_ra=0.0, base_dec=0.0):
        self.assertEqual(self.h.lib.host_tracking_start(base_ra, base_dec, 1), MOTOR_OK)
        self.h.wait_status(STATUS_TRACKING)

    def _authorize(self, axis, velocity, auth_id):
        return self.h.lib.host_move_axis_authorize(axis, velocity, auth_id)

    def _config(self):
        return self.h.lib.host_continuous_config()

    def _pending(self):
        return self.h.lib.host_continuous_pending_target()

    def _wait_config(self, config, timeout=5.0):
        self.h.wait_until(lambda: self._config() == config, timeout, f"config={config}")

    def _wait_pending_none(self, timeout=5.0):
        self.h.wait_until(lambda: self._pending() == PENDING_NONE, timeout,
                          "pending transition complete")

    def _wait_status(self, status, timeout=5.0):
        self.h.wait_status(status, timeout)

    # ── promotion ───────────────────────────────────────────────────────────

    def test_promotion_from_maintained_fine(self):
        # A manual above the Fine ceiling during maintained Fine tracking promotes to High,
        # preserving the base and establishing the authorization.
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._config(), CONFIG_FINE)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)
        self._wait_config(CONFIG_HIGH)
        self.assertEqual(h.lib.host_microsteps_active(), h.high_mres(), "High MRES applied")
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 42, "authorization established")
        self.assertEqual(h.lib.host_tracking_maintained(), 1, "maintained tracking preserved")
        self.assertAlmostEqual(h.lib.host_ra_velocity_dps(), SIDEREAL_DPS + self._promote_velocity(), places=5)

    def test_promotion_from_moveaxis_session(self):
        # A standalone (non-maintained) MoveAxis session also promotes to High.
        h = self.h
        fine = self._fine_ceiling()
        high = self._high_ceiling()
        self.assertEqual(h.lib.host_continuous_begin_moveaxis(fine * 0.5, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_FINE)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)
        self._wait_config(CONFIG_HIGH)
        self.assertEqual(h.lib.host_tracking_maintained(), 0, "still non-maintained")

    def test_once_high_subsequent_updates_stay_high(self):
        # Once High is established for manual motion, subsequent lower updates remain High.
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)
        self._wait_config(CONFIG_HIGH)
        self.assertEqual(self._authorize(0, 0.1, 43), MOTOR_OK)   # lower velocity
        self.assertEqual(self._config(), CONFIG_HIGH, "no demotion on a lower manual velocity")
        self.assertAlmostEqual(self.h.lib.host_ra_velocity_dps(), SIDEREAL_DPS + 0.1, places=5)

    # ── restoration ─────────────────────────────────────────────────────────

    def test_restoration_after_manual_cancel(self):
        # The last manual motion ending restores the preceding Fine tracking configuration.
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)
        self._wait_config(CONFIG_HIGH)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)
        self._wait_config(CONFIG_FINE)
        self.assertEqual(h.lib.host_microsteps_active(), h.fine_mres(), "Fine MRES restored")
        self.assertEqual(h.lib.host_tracking_maintained(), 1, "maintained tracking preserved")
        self.assertAlmostEqual(h.lib.host_ra_velocity_dps(), SIDEREAL_DPS, places=5,
                               msg="base tracking velocity restored")

    def test_restoration_after_manual_expiry(self):
        # Expiry of the last manual authorization also restores the preceding configuration.
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)
        self._wait_config(CONFIG_HIGH)
        h.wait_until(lambda: h.lib.host_move_axis_auth_id(0) == 0, 3.0, "manual expired")
        self._wait_config(CONFIG_FINE)
        self.assertEqual(h.lib.host_tracking_maintained(), 1, "maintained tracking survives")
        self.assertAlmostEqual(h.lib.host_ra_velocity_dps(), SIDEREAL_DPS, places=5)

    def test_no_restoration_for_high_tracking(self):
        # A session whose tracking configuration is High does not restore Fine when a manual ends.
        h = self.h
        high = self._high_ceiling()
        self._begin(self._promote_velocity(), 0.0)                     # fast base -> starts High
        self.assertEqual(self._config(), CONFIG_HIGH)
        self.assertEqual(self._authorize(0, high * 0.3, 42), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)   # release the manual
        self._wait_pending_none()
        self.assertEqual(self._config(), CONFIG_HIGH, "no restoration: tracking needs High")

    # ── hot replacement ─────────────────────────────────────────────────────

    def test_new_moveaxis_cancels_restoration(self):
        # A new manual during an in-flight restoration cancels it and replaces the velocity
        # directly (stays High).
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)
        self._wait_config(CONFIG_HIGH)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)   # begin restoration
        self.assertEqual(self._pending(), PENDING_FINE, "restoration pending")
        self.assertEqual(self._authorize(0, high * 0.4, 43), MOTOR_OK)   # cancels restoration
        self._wait_pending_none()
        self.assertEqual(self._config(), CONFIG_HIGH, "restoration cancelled; stays High")
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 43, "new authorization established")
        self.assertAlmostEqual(h.lib.host_ra_velocity_dps(), SIDEREAL_DPS + high * 0.4, places=5)

    # ── base update during promotion ────────────────────────────────────────

    def test_base_update_keeps_fine_ceiling_during_promotion(self):
        # A base update during a temporary promotion keeps the tracking configuration's (Fine)
        # ceiling, so the promotion stays temporary and restoration remains possible.
        h = self.h
        fine = self._fine_ceiling()
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)
        self._wait_config(CONFIG_HIGH)
        self.assertEqual(h.lib.host_continuous_set_base(high * 0.8, 0.0), MOTOR_OK)
        # base saturated to the Fine ceiling; the manual is preserved, clamped to the High ceiling
        # when the composed base + manual would exceed it (BFT: High/Fine ≈ 1.875 < 2).
        self.assertEqual(self._config(), CONFIG_HIGH, "still promoted (manual active)")
        self.assertAlmostEqual(h.lib.host_ra_velocity_dps(),
                               min(fine + self._promote_velocity(), high), places=5,
                               msg="base saturated to Fine ceiling, manual preserved")
        # Releasing the manual restores Fine with the Fine-saturated base.
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)
        self._wait_config(CONFIG_FINE)
        self.assertAlmostEqual(h.lib.host_ra_velocity_dps(), fine, places=5,
                               msg="base tracking at the Fine ceiling after restoration")

    # ── both axes ───────────────────────────────────────────────────────────

    def test_both_axes_promote_and_restore(self):
        # The global configuration promotes both axes for manual motion and restores both when the
        # last manual ends; separate authorizations are respected.
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)   # RA promotes
        self._wait_config(CONFIG_HIGH)
        self.assertEqual(self._authorize(1, high * 0.3, 43), MOTOR_OK)   # DEC manual
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)           # RA released
        self.assertEqual(self._config(), CONFIG_HIGH, "DEC manual still active")
        self.assertEqual(self._authorize(1, 0.0, 0), MOTOR_OK)           # DEC released
        self._wait_config(CONFIG_FINE)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 0)
        self.assertEqual(h.lib.host_move_axis_auth_id(1), 0)

    # ── protective termination ──────────────────────────────────────────────

    def test_stop_cancels_pending_promotion(self):
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)   # promotes
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_OK)
        self._wait_status(STATUS_READY)
        self.assertEqual(self._config(), -1, "session terminated")
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 0, "authorization cleared")
        self.assertEqual(h.lib.host_has_hardware_fault(), 0, "STOP is not a fault")

    def test_stop_cancels_pending_restoration(self):
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)
        self._wait_config(CONFIG_HIGH)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)   # begin restoration
        self.assertEqual(self._pending(), PENDING_FINE)
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_OK)      # cancels restoration
        self._wait_status(STATUS_READY)
        self.assertEqual(self._config(), -1, "session terminated")
        self.assertEqual(h.lib.host_has_hardware_fault(), 0, "STOP is not a fault")

    def test_park_cancels_pending_transition(self):
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)   # promotes
        self.assertEqual(h.lib.host_motors_park(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), 3, "PARKED")
        self.assertEqual(self._config(), -1, "session terminated")

    def test_fault_cancels_pending_transition(self):
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)   # promotes
        self.assertEqual(h.lib.host_enter_hardware_fault(), 1)
        self.assertEqual(h.lib.host_status(), 4, "ERROR")
        self.assertEqual(self._config(), -1, "session terminated")

    def test_limit_cancels_pending_transition(self):
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)   # promotes
        h.lib.host_gen_force_limit_finish(0)
        self._wait_status(STATUS_READY)
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT)
        self.assertEqual(self._config(), -1, "session terminated")

    # ── telemetry ───────────────────────────────────────────────────────────

    def test_physical_vs_pending_telemetry(self):
        # During a restoration the active (physical) configuration remains High while the pending
        # target is Fine; active_config only flips to Fine once the switch completes.
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)
        self._wait_config(CONFIG_HIGH)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)   # begin restoration
        self.assertEqual(self._pending(), PENDING_FINE, "pending target is Fine")
        self.assertEqual(self._config(), CONFIG_HIGH, "active (physical) config stays High")
        self.assertEqual(h.lib.host_microsteps_active(), h.high_mres(),
                         "physical MRES still High during the deceleration")
        self._wait_config(CONFIG_FINE)
        self.assertEqual(self._pending(), PENDING_NONE, "no pending switch after completion")

    def test_pulse_guide_rejected_during_restoration(self):
        # PulseGuide is rejected during an in-flight restoration (never triggers a config change)
        # and accepted again once the restoration completes.
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)
        self._wait_config(CONFIG_HIGH)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)   # begin restoration
        self.assertEqual(self._pending(), PENDING_FINE)
        self.assertEqual(h.lib.host_motors_guide(0, 0.1, 1000), MOTOR_ERR_NOT_READY)
        self._wait_config(CONFIG_FINE)
        self.assertEqual(h.lib.host_motors_guide(0, 0.1, 1000), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        h.wait_not_guiding(timeout=5.0)

    # ── finalization edge cases (independent-review corrections) ───────────

    def test_authorization_expiry_during_switch_restores(self):
        # A manual authorization expiring during the (injected) TMC switch restores the tracking
        # configuration instead of resuming High with an unauthorized manual.
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)   # promote
        self.assertEqual(self._pending(), PENDING_HIGH, "promotion pending")
        h.lib.host_arm_expire_on_switch()   # expire the authorization during the switch
        # The promotion is cancelled and the session restored to Fine in one finalization pass:
        # wait for the transition to fully settle (pending none AND physical config Fine).
        h.wait_until(lambda: self._pending() == PENDING_NONE and self._config() == CONFIG_FINE,
                     5.0, "restoration after switch-expiry")
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 0, "manual authorization expired")
        self.assertEqual(h.lib.host_move_axis_ra_active(), 0, "manual removed")
        self.assertEqual(h.lib.host_tracking_maintained(), 1, "maintained tracking survives")
        self.assertAlmostEqual(h.lib.host_ra_velocity_dps(), SIDEREAL_DPS, places=5,
                               msg="base tracking restored")

    def test_limit_during_transition_finalization(self):
        # A limit recorded during the transition finalization is preserved: no configuration
        # switch and no resume — the existing LIMIT termination path completes.
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)   # promote
        h.lib.host_force_limit_in_resume()   # record a limit during the finalization
        self._wait_status(STATUS_READY)
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT)
        self.assertEqual(self._config(), -1, "session terminated")
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 0, "authorization invalidated")
        self.assertEqual(h.lib.host_has_hardware_fault(), 0, "a limit is not a fault")

    def test_failed_tmc_switch_never_advertises_target(self):
        # A failed TMC switch latches a fault and never advertises the target as the applied
        # configuration (the physical resolution stays Fine).
        if self.h.fine_mres() == self.h.high_mres():
            self.skipTest("promotion does not switch MRES when Fine and High share a resolution")
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        h.lib.host_tmc_set_microsteps_fail(1)   # make the microstep switch fail
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)   # promote (switch fails)
        h.wait_until(lambda: h.lib.host_has_hardware_fault() == 1, 5.0, "hardware fault latched")
        self.assertEqual(h.lib.host_status(), 4, "ERROR")
        self.assertEqual(self._config(), -1, "session reset by the fault")
        self.assertEqual(h.lib.host_microsteps_active(), h.fine_mres(),
                         "physical resolution never became High")

    def test_deferred_update_preserves_zero_limited_velocity(self):
        # While a configuration switch is decelerating to rest, the limited target velocity stays
        # zero even when a base update is deferred; the updated base is applied after restoration.
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)   # promote
        self._wait_config(CONFIG_HIGH)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)   # begin restoration (rapid decel)
        self.assertEqual(self._pending(), PENDING_FINE)
        # A base update during the pending restoration is deferred (not published): limited_dps
        # must remain zero while the generator is still heading toward rest.
        new_base = self._fine_ceiling() * 0.25
        self.assertEqual(h.lib.host_continuous_set_base(new_base, 0.0), MOTOR_OK)
        self.assertAlmostEqual(h.lib.host_ra_limited_dps(), 0.0, places=6,
                               msg="limited target stays zero during the deceleration")
        self._wait_config(CONFIG_FINE)
        self.assertAlmostEqual(h.lib.host_ra_velocity_dps(), new_base, places=5,
                               msg="updated base velocity applied after restoration")

    def test_tracking_stop_during_promotion(self):
        # TRACKING_STOP during an in-flight promotion cancels it and terminates the session.
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)   # promote
        self.assertEqual(h.lib.host_tracking_stop(), MOTOR_OK)
        self._wait_status(STATUS_READY)
        self.assertEqual(self._config(), -1, "session terminated")
        self.assertEqual(h.lib.host_has_hardware_fault(), 0)

    def test_tracking_stop_during_restoration(self):
        # TRACKING_STOP during an in-flight restoration cancels it and terminates the session.
        h = self.h
        high = self._high_ceiling()
        self._begin(SIDEREAL_DPS, 0.0)
        self.assertEqual(self._authorize(0, self._promote_velocity(), 42), MOTOR_OK)
        self._wait_config(CONFIG_HIGH)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)   # begin restoration
        self.assertEqual(self._pending(), PENDING_FINE)
        self.assertEqual(h.lib.host_tracking_stop(), MOTOR_OK)
        self._wait_status(STATUS_READY)
        self.assertEqual(self._config(), -1, "session terminated")
        self.assertEqual(h.lib.host_has_hardware_fault(), 0)


if __name__ == "__main__":
    unittest.main()
