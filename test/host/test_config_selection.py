"""Host tests — initial Fine/Dynamic configuration selection (MA09 CP2).

Covers the approved initial continuous-session selection policy:
- TRACKING from REST selects Fine when both axes' base velocities fit Fine, else Dynamic
  when they fit Dynamic, else the request is rejected.
- TRACKING(0,0) selects Fine.
- Standalone MoveAxis from REST selects Dynamic.
- The selected configuration is fixed for the session: no automatic downgrade, and (in CP2,
  before promotion) a TRACKING update requiring Dynamic from a Fine session is rejected with
  the session preserved.
- Both configurations use StealthChop; the configuration identity is explicit, so a profile
  whose Fine and Dynamic MRES coincide (Monturita) is still distinguished by ceiling.
"""
import unittest

from harness import Harness, STATUS_READY, STATUS_TRACKING

MOTOR_OK = 0
MOTOR_ERR_OUT_OF_RANGE = 2

CONFIG_FINE = 0
CONFIG_DYNAMIC = 1

SIDEREAL_DPS = 0.004178074


class ConfigSelectionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _tracking(self, ra, dec, op=1):
        return self.h.lib.host_tracking_start(ra, dec, op)

    def _config(self):
        return self.h.lib.host_continuous_config()

    # ── initial selection ─────────────────────────────────────────────────

    def test_zero_base_selects_fine(self):
        self.assertEqual(self._tracking(0.0, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_FINE)
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.fine_mres())

    def test_ordinary_sidereal_selects_fine(self):
        self.assertEqual(self._tracking(0.004178074, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_FINE)

    def test_fine_compatible_positive_and_negative(self):
        self.assertEqual(self._tracking(0.2, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_FINE)
        self.h.reset()
        self.assertEqual(self._tracking(-0.2, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_FINE)

    def test_fine_boundary_exact(self):
        # Exactly at the Fine ceiling is admissible (inclusive boundary).
        self.assertEqual(self._tracking(self.h.fine_max_dps(), 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_FINE)

    def test_fast_base_selects_dynamic(self):
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.dynamic_mres())

    def test_dynamic_negative(self):
        self.assertEqual(self._tracking(-1.0, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)

    def test_dynamic_boundary_exact(self):
        self.assertEqual(self._tracking(self.h.lib.host_max_continuous_dps(), 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)

    def test_both_axes_fine(self):
        self.assertEqual(self._tracking(0.1, -0.1), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_FINE)

    def test_one_axis_requires_dynamic(self):
        # RA requires Dynamic (1.0 > Fine ceiling), DEC fits Fine (0.1); both axes are
        # evaluated, so the session selects Dynamic.
        self.assertEqual(self._tracking(1.0, 0.1), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)

    def test_exceeding_dynamic_rejected(self):
        v = self.h.lib.host_max_continuous_dps() + 0.5
        self.assertEqual(self._tracking(v, 0.0), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self.h.lib.host_status(), STATUS_READY)

    def test_rejected_preserves_state(self):
        v = self.h.lib.host_max_continuous_dps() + 0.5
        self.assertEqual(self._tracking(v, 0.0), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self.h.lib.host_status(), STATUS_READY)
        self.assertEqual(self.h.lib.host_tracking_maintained(), 0)
        # A subsequent valid request admits cleanly.
        self.assertEqual(self._tracking(0.004, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_FINE)

    def test_standalone_moveaxis_selects_dynamic(self):
        self.assertEqual(self.h.lib.host_move_axis_authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.dynamic_mres())

    # ── configuration application ─────────────────────────────────────────

    def test_stealthchop_in_both_configurations(self):
        self.assertEqual(self._tracking(0.004, 0.0), MOTOR_OK)
        self.assertEqual(self.h.lib.host_chop_mode(), 0)  # StealthChop
        self.h.reset()
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        self.assertEqual(self.h.lib.host_chop_mode(), 0)  # StealthChop

    # ── session lifecycle (interim CP2 behavior) ──────────────────────────

    def test_no_downgrade_from_dynamic(self):
        # A Dynamic session stays Dynamic even when the base drops to a Fine-compatible rate.
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)
        self.assertEqual(self._tracking(0.004, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.dynamic_mres())

    def test_fine_to_dynamic_promotion(self):
        # A base velocity above the Fine ceiling promotes Fine to Dynamic (CP4).
        self.assertEqual(self._tracking(0.004, 0.0), MOTOR_OK)   # Fine
        self.assertEqual(self._config(), CONFIG_FINE)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)     # promotes to Dynamic
        self.assertEqual(self._config(), CONFIG_DYNAMIC)
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.dynamic_mres())

    def test_promotion_applies_admitted_base_velocity(self):
        # Promotion applies the requested (Dynamic) base velocity, replacing the old Fine base.
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)   # Fine, sidereal base
        self.assertEqual(self._config(), CONFIG_FINE)
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)            # promotes
        self.assertEqual(self._config(), CONFIG_DYNAMIC)
        self.assertAlmostEqual(self.h.lib.host_ra_velocity_dps(), 1.0, places=6)

    # ── configuration lifecycle (CP2-R R02) ────────────────────────────────

    def test_stop_terminates_fine_and_resets_config(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_FINE)
        self.assertEqual(self.h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(self.h.lib.host_status(), STATUS_READY)
        self.assertEqual(self._config(), -1, "no session after STOP")

    def test_stop_terminates_dynamic_and_resets_config(self):
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)
        self.assertEqual(self.h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(self._config(), -1, "no session after STOP")

    def test_new_session_selects_independently_after_stop(self):
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)          # Dynamic
        self.assertEqual(self.h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)  # Fine after STOP
        self.assertEqual(self._config(), CONFIG_FINE)

    def test_tracking_update_within_fine_preserves_mres_and_applies_base(self):
        self.assertEqual(self._tracking(SIDEREAL_DPS, 0.0), MOTOR_OK)
        mres = self.h.lib.host_microsteps_active()
        self.assertEqual(self._tracking(0.1, 0.0), MOTOR_OK)  # Fine-compatible base update
        self.assertEqual(self._config(), CONFIG_FINE)
        self.assertEqual(self.h.lib.host_microsteps_active(), mres)
        self.assertAlmostEqual(self.h.lib.host_ra_velocity_dps(), 0.1, places=6)

    def test_tracking_update_within_dynamic_preserves_config(self):
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        mres = self.h.lib.host_microsteps_active()
        self.assertEqual(self._tracking(2.0, 0.0), MOTOR_OK)  # Dynamic-compatible base update
        self.assertEqual(self._config(), CONFIG_DYNAMIC)
        self.assertEqual(self.h.lib.host_microsteps_active(), mres)

    def test_slew_and_track_selects_fine(self):
        self.assertEqual(self.h.lib.host_slew_and_track(0.1, 0.0, SIDEREAL_DPS, 0.0, 1),
                         MOTOR_OK)
        self.h.wait_status(STATUS_TRACKING, timeout=30.0)
        self.assertEqual(self._config(), CONFIG_FINE)

    def test_slew_and_track_selects_dynamic(self):
        self.assertEqual(self.h.lib.host_slew_and_track(0.1, 0.0, 1.0, 0.0, 1), MOTOR_OK)
        self.h.wait_status(STATUS_TRACKING, timeout=30.0)
        self.assertEqual(self._config(), CONFIG_DYNAMIC)


if __name__ == "__main__":
    unittest.main()
