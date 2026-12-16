"""Host tests — unified TRACKING command (ASTRO01.7.5.5, MOUNT v4 contract §9/§11).

`motors_tracking_start(ra_vel, dec_vel)` establishes maintained tracking from REST and
establishes/updates the base velocities from TRACKING while preserving the admitted manual
and timed components.  The fixed configuration selection is firmware-owned (Fine/Dynamic),
and a zero base velocity is a valid maintained tracking request, not an implicit STOP.
These tests drive the production entry point directly.
"""
import time
import unittest

from harness import Harness

MOTOR_OK = 0
MOTOR_ERR_OUT_OF_RANGE = 2
MOTOR_ERR_HARDWARE_ERROR = 4
MOTOR_ERR_PARKED = 5
MOTOR_ERR_BUSY = 6
MOTOR_ERR_POSITION_UNCERTAIN = 8

STATUS_READY = 0
STATUS_SLEWING = 1
STATUS_TRACKING = 2
STATUS_PARKED = 3
STATUS_ERROR = 4


class TrackingStartTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()
        self.h.lib.host_set_dec_deg(90.0)   # DEC clear of the pole and limits

    def _tracking(self, ra_dps, dec_dps, op_id=1):
        return self.h.lib.host_tracking_start(ra_dps, dec_dps, op_id)

    def _wait_move(self, axis):
        getter = self.h.lib.host_ra_steps if axis == 0 else self.h.lib.host_dec_steps
        start = getter()
        self.h.wait_until(lambda: getter() != start, 1.0, f"axis {axis} moves")

    def _steps_per_deg(self):
        """Canonical steps per degree (deg/s -> steps/s), matching the firmware scale."""
        return (self.h.canonical_microsteps() * self.h.lib.host_gear_ratio()
                / self.h.lib.host_full_step_deg())

    # ── establishment from REST ──────────────────────────────────────────────

    def test_rest_establishes_maintained_tracking(self):
        h = self.h
        self.assertEqual(self._tracking(0.5, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING)
        self.assertEqual(h.lib.host_tracking_maintained(), 1,
                         "unified TRACKING knows velocities, not astronomical modes")
        # 0.5 deg/s fits the Fine configuration, so Fine is selected.
        self.assertEqual(h.lib.host_microsteps_active(), h.fine_mres())
        self._wait_move(0)

    def test_zero_base_velocity_is_valid_tracking(self):
        # TRACKING(0,0) is a valid zero-base maintained session, not an implicit STOP:
        # it establishes TRACKING with no base movement.
        h = self.h
        self.assertEqual(self._tracking(0.0, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING)
        self.assertEqual(h.lib.host_tracking_maintained(), 1)
        ra0 = h.lib.host_ra_steps()
        dec0 = h.lib.host_dec_steps()
        time.sleep(0.05)
        self.assertEqual(h.lib.host_ra_steps(), ra0, "zero base must not move RA")
        self.assertEqual(h.lib.host_dec_steps(), dec0, "zero base must not move DEC")

    def test_identical_request_is_noop(self):
        # An identical base-velocity request does not reconfigure the resolution or
        # chopper, and does not replace the principal operation identity: the second
        # request uses a different transaction id, which the TRACKING-update path must
        # not commit over the original one.
        h = self.h
        self.assertEqual(self._tracking(0.5, 0.0, op_id=42), MOTOR_OK)
        mres = h.lib.host_microsteps_active()
        chop = h.lib.host_chop_mode()
        self._wait_move(0)
        self.assertEqual(self._tracking(0.5, 0.0, op_id=7), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING)
        self.assertEqual(h.lib.host_microsteps_active(), mres, "no MRES reconfiguration")
        self.assertEqual(h.lib.host_chop_mode(), chop, "no chopper reconfiguration")
        self.assertEqual(h.lib.host_operation_id(), 42,
                         "the original principal operation identity is preserved")
        self._wait_move(0)   # the session keeps moving under the original identity

    # ── update from TRACKING preserves manual and timed ─────────────────────

    def test_update_preserves_manual_component(self):
        # Establishing the base over an active MoveAxis (manual) session preserves the
        # manual correction and its renewable authorization, and marks the session maintained.
        h = self.h
        ceiling = h.fine_max_velocity_dps()
        manual = ceiling * 0.4   # manual fraction leaves room for the base
        self.assertEqual(h.lib.host_move_axis_authorize(0, manual, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_tracking_maintained(), 0, "MoveAxis session is non-maintained")
        base = ceiling * 0.4     # base + manual stays within the Fine ceiling
        self.assertEqual(self._tracking(base, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING)
        self.assertEqual(h.lib.host_tracking_maintained(), 1, "now maintained")
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 42, "manual authorization preserved")
        self._wait_move(0)

    def test_update_preserves_timed_correction(self):
        h = self.h
        self.assertEqual(self._tracking(0.5, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_motors_guide(0, 0.1, 1000), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(self._tracking(0.7, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1, "timed correction preserved across base update")
        h.wait_not_guiding(timeout=5.0)

    # ── maintained-tracking atomicity ───────────────────────────────────────

    def test_saturated_update_preserves_maintained(self):
        # A base update above the active ceiling is saturated (never rejected), and the
        # maintained flag is preserved.
        h = self.h
        self.assertEqual(self._tracking(0.5, 0.0), MOTOR_OK)
        self.assertEqual(self._tracking(h.high_max_velocity_dps() * 1.5, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING, "session survives")
        self.assertEqual(h.lib.host_tracking_maintained(), 1, "maintained flag preserved")
        self._wait_move(0)

    def test_saturated_update_bounds_base_velocity(self):
        # A base above the active (Fine) ceiling is saturated to the Fine ceiling; the active
        # configuration is immutable (stays Fine).
        h = self.h
        self.assertEqual(self._tracking(0.5, 0.0), MOTOR_OK)
        above = h.high_max_velocity_dps() * 1.5
        self.assertEqual(self._tracking(above, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_continuous_config(), 0, "active configuration stays Fine")
        self.assertAlmostEqual(abs(h.lib.host_ra_velocity_dps()),
                               h.fine_max_velocity_dps(), places=6,
                               msg="saturated base must equal the active Fine ceiling")

    def test_saturated_update_promotes_moveaxis_session(self):
        # A base update over a MoveAxis session is saturated (never rejected) and promotes the
        # session to maintained; the manual authorization is preserved (the manual is re-saturated
        # but not cancelled).
        h = self.h
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_tracking_maintained(), 0)
        ceiling = h.fine_max_velocity_dps()
        self.assertEqual(self._tracking(ceiling - 0.2, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_tracking_maintained(), 1, "promoted to maintained")
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 42, "manual authorization preserved")

    def test_base_update_saturates_existing_manual(self):
        # A base velocity that is individually valid is saturated when its combination with the
        # existing manual exceeds the active ceiling: the manual is re-saturated to the remaining
        # capacity, never the base.  The session is promoted to maintained and the authorization is
        # preserved (the manual is re-saturated but not cancelled).
        h = self.h
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 42), MOTOR_OK)  # Fine session
        ceiling = h.fine_max_velocity_dps()
        self.assertEqual(self._tracking(ceiling - 0.2, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_tracking_maintained(), 1, "session promoted to maintained")
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 42, "manual authorization preserved")
        # base (ceiling-0.2) + manual 0.5 -> manual re-saturated to 0.2; effective == ceiling.
        self.assertAlmostEqual(h.lib.host_ra_velocity_dps(), ceiling, places=5)

    # ── admission preconditions ─────────────────────────────────────────────

    def test_rejected_during_slewing(self):
        h = self.h
        self.assertEqual(h.lib.host_slew_to(10.0, 90.0, 1), 0)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(self._tracking(0.5, 0.0), MOTOR_ERR_BUSY)
        h.wait_status(STATUS_READY, timeout=30.0)

    def test_rejected_when_parked(self):
        h = self.h
        h.lib.host_motors_park()
        self.assertEqual(self._tracking(0.5, 0.0), MOTOR_ERR_PARKED)
        self.assertEqual(h.lib.host_status(), STATUS_PARKED, "PARKED preserved")

    def test_rejected_on_error(self):
        h = self.h
        h.lib.host_enter_hardware_fault()
        self.assertEqual(self._tracking(0.5, 0.0), MOTOR_ERR_HARDWARE_ERROR)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR, "ERROR preserved")
        self.assertEqual(h.lib.host_has_hardware_fault(), 1, "fault latch preserved")

    def test_rejected_position_uncertain(self):
        h = self.h
        h.lib.host_update_power(0)
        h.lib.host_update_power(1)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(self._tracking(0.5, 0.0), MOTOR_ERR_POSITION_UNCERTAIN)

    def test_rejects_nonfinite_velocity(self):
        h = self.h
        self.assertEqual(self._tracking(float("nan"), 0.0), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._tracking(float("inf"), 0.0), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_status(), STATUS_READY, "no session established")
        self.assertEqual(h.lib.host_ra_steps(), 0, "no movement")

    def test_ceiling_exceeding_velocity_saturated(self):
        h = self.h
        # A base velocity above the effective High ceiling is saturated to the High ceiling,
        # never rejected (MA10 saturation).
        above = h.high_max_velocity_dps() * 2.0
        self.assertEqual(self._tracking(above, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING)
        self.assertLessEqual(abs(h.lib.host_ra_velocity_dps()),
                             h.high_max_velocity_dps() + 1e-6)


if __name__ == "__main__":
    unittest.main()
